"""Source-preserving, offline conversions for the existing native asset job.

The caller, not an exported file, selects every adapter and local tool. A
completed conversion is an input to Unreal, never an installer decision.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import wave

from compile_definitions import digest, pinned_file, read
from validate import decode_json, require, sha


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':'),
                                     allow_nan=False).encode('utf-8')).hexdigest()


def select(rows, selector):
    require(isinstance(rows, list), 'Missing original GLB table')
    if type(selector) is int:
        require(0 <= selector < len(rows), 'Original GLB index is out of range')
        return selector, rows[selector]
    matches = [(index, row) for index, row in enumerate(rows) if row.get('name') == selector]
    require(isinstance(selector, str) and selector and len(matches) == 1, 'Expected one exact original GLB name')
    return matches[0]


def glb(source):
    """Only self-contained originals. Never resolve a producer-controlled
    URI, addon, script, network resource or adjacent file during conversion."""
    with source.open('rb') as stream:
        header = stream.read(20)
        require(len(header) == 20, 'Truncated GLB header')
        magic, version, size, count, kind = struct.unpack('<4sIII4s', header)
        require(magic == b'glTF' and version == 2 and size == source.stat().st_size and
                kind == b'JSON' and 0 < count <= size - 28 and count % 4 == 0, 'Invalid binary glTF 2.0')
        data = decode_json(stream.read(count))
        binary = stream.read(8)
        require(len(binary) == 8, 'Missing original GLB buffer')
        amount, kind = struct.unpack('<I4s', binary)
        offset = stream.tell()
    require(kind == b'BIN\0' and offset + amount == size and amount % 4 == 0 and
            data['asset']['version'] == '2.0' and len(data['buffers']) == 1 and
            type(data['buffers'][0]['byteLength']) is int and
            0 <= amount - data['buffers'][0]['byteLength'] <= 3,
            'Expected one exact embedded GLB buffer')
    pending = [data]
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            require('uri' not in value, 'A self-contained GLB may not name external inputs')
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
        elif isinstance(value, float):
            require(math.isfinite(value), 'GLB contains a nonfinite property')
    return data, offset


def span(data, view):
    _, row = select(data['bufferViews'], view)
    start, size = row.get('byteOffset', 0), row['byteLength']
    require(type(row['buffer']) is int and row['buffer'] == 0 and type(start) is int and type(size) is int and
            start >= 0 and size > 0 and start + size <= data['buffers'][0]['byteLength'],
            'GLB buffer view falls outside its original byte region')
    return start, size


def original_image(source, data, offset, selector, output=None):
    index, image = select(data['images'], selector)
    mime = image['mimeType']
    suffix = {'image/png': '.png', 'image/jpeg': '.jpg'}.get(mime)
    require(suffix, 'An original GLB texture must be an embedded PNG or JPEG')
    start, size = span(data, image['bufferView'])
    hasher = hashlib.sha256()
    with source.open('rb') as stream:
        stream.seek(offset + start)
        head = stream.read(min(size, 8))
        require((mime == 'image/png' and head == b'\x89PNG\r\n\x1a\n') or
                (mime == 'image/jpeg' and head.startswith(b'\xff\xd8\xff')), 'Texture MIME differs from original bytes')
        stream.seek(offset + start)
        destination = (output / ('image' + suffix)).open('xb') if output else None
        try:
            remaining = size
            while remaining:
                chunk = stream.read(min(remaining, 1 << 20))
                require(chunk, 'Truncated source image')
                if destination:
                    destination.write(chunk)
                hasher.update(chunk)
                remaining -= len(chunk)
            if destination:
                destination.flush()
                os.fsync(destination.fileno())
        finally:
            if destination:
                destination.close()
    return {'filename': 'image' + suffix, 'image': index, 'mime': mime, 'source_offset': offset + start,
            'size': size, 'sha256': hasher.hexdigest()}


def original_material(source, data, offset, spec, scope):
    index, material = select(data['materials'], spec['material'])
    require(set(spec) == {'adapter', 'material', 'parent', 'scalars', 'vectors', 'textures'} and
            re.fullmatch(r'/Game/[A-Za-z0-9_/]+\.[A-Za-z0-9_]+', spec['parent']),
            'Select an original material and explicit parameter names on its real native parent')
    pbr = material.get('pbrMetallicRoughness', {})
    result = {'schema': 'noworld.material-instance/1', 'parent': spec['parent'],
              'scalars': {}, 'vectors': {}, 'textures': {}}
    outputs = {}
    for prop, field in spec['scalars'].items():
        require(field in ('metallicFactor', 'roughnessFactor', 'alphaCutoff'), 'Unknown native scalar binding')
        value = (material if field == 'alphaCutoff' else pbr)[field]
        require(type(value) in (float, int) and math.isfinite(value), 'Original scalar is not finite')
        result['scalars'][prop] = value
    for prop, field in spec['vectors'].items():
        require(field == 'baseColorFactor' and len(pbr[field]) == 4, 'Expected a four-channel authored color')
        result['vectors'][prop] = pbr[field]
    for prop, binding in spec['textures'].items():
        field = binding['field']
        relative = binding['relative_path']
        require(set(binding) == {'field', 'relative_path'} and
                re.fullmatch(r'[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', relative) and
                field in ('baseColorTexture', 'metallicRoughnessTexture', 'normalTexture',
                          'occlusionTexture', 'emissiveTexture'), 'Invalid original PBR texture binding')
        slot = (pbr if field in ('baseColorTexture', 'metallicRoughnessTexture') else material)[field]
        require(not slot.get('extensions') and slot.get('texCoord', 0) == 0,
                'Transformed or secondary UV inputs need a compatible authored material route')
        _, texture = select(data['textures'], slot['index'])
        original = original_image(source, data, offset, texture['source'])
        package = scope + '/' + relative
        result['textures'][prop] = package + '.' + relative.rsplit('/', 1)[-1]
        outputs[prop] = {'relative_path': relative, 'sha256': original['sha256'],
                         'srgb': field in ('baseColorTexture', 'emissiveTexture')}
    require(any(result[key] for key in ('scalars', 'vectors', 'textures')),
            'An empty material override is not an original conversion')
    return result, {'material': index, 'required_textures': outputs}


def pcm_proof(source, output, spec):
    # STREAMINFO's MD5 is the complete, interleaved little-endian signed
    # source samples, not a file hash. WAV uses unsigned values at eight bits.
    with source.open('rb') as stream:
        header = stream.read(42)
    require(len(header) == 42 and header[:4] == b'fLaC' and header[4] & 127 == 0 and
            int.from_bytes(header[5:8], 'big') == 34, 'Expected a complete FLAC STREAMINFO block')
    packed = int.from_bytes(header[18:26], 'big')
    rate, channels, bits, frames = packed >> 44, ((packed >> 41) & 7) + 1, ((packed >> 36) & 31) + 1, packed & ((1 << 36) - 1)
    expected = header[26:42].hex()
    require(bits in (8, 16, 24, 32) and rate > 0, 'The original sample width needs a matching PCM representation')
    if expected == '0' * 32:
        expected = spec.get('pcm_md5')
    require(isinstance(expected, str) and re.fullmatch(r'[0-9a-f]{32}', expected) and expected != '0' * 32 and
            spec.get('pcm_md5', expected) == expected, 'Original PCM identity is absent or conflicting')
    hasher = hashlib.md5(usedforsecurity=False)  # FLAC content check; file identity is SHA-256.
    try:
        with wave.open(str(output), 'rb') as audio:
            require(audio.getnchannels() == channels and audio.getframerate() == rate and
                    audio.getsampwidth() * 8 == bits and audio.getcomptype() == 'NONE' and
                    audio.getnframes() > 0 and (not frames or audio.getnframes() == frames),
                    'The conversion changed the channel layout, sample clock, width or duration')
            frames = audio.getnframes()
            remaining = frames
            flip = bytes(x ^ 128 for x in range(256))
            while remaining:
                count = min(remaining, 65536)
                chunk = audio.readframes(count)
                require(len(chunk) == count * channels * (bits // 8), 'Incomplete decoded sample stream')
                hasher.update(chunk.translate(flip) if bits == 8 else chunk)
                remaining -= count
    except (wave.Error, EOFError) as exc:
        raise ValueError('The selected decoder did not produce native PCM WAV') from exc
    require(hasher.hexdigest() == expected, 'The converted samples differ from the original FLAC')
    return {'sample_rate': rate, 'channels': channels, 'bits': bits, 'frames': frames, 'pcm_md5': expected}


def conversion_request(original, target, scope):
    spec = target['conversion']
    adapter = spec['adapter']
    kind = target['asset_class']
    allowed = {'glb.image/1': ('model/gltf-binary', ('Texture2D',)),
               'glb.material/1': ('model/gltf-binary', ('MaterialInstanceConstant',)),
               'glb.fbx/1': ('model/gltf-binary', ('StaticMesh', 'SkeletalMesh', 'AnimSequence')),
               'flac.pcm-wav/1': ('audio/flac', ('SoundWave',))}
    require(adapter in allowed and original['mime'] == allowed[adapter][0] and kind in allowed[adapter][1],
            'The selected conversion does not match the retained source format and native consumer')
    tools = {}
    if adapter in ('flac.pcm-wav/1', 'glb.fbx/1'):
        if adapter == 'flac.pcm-wav/1':
            require(set(spec) <= {'adapter', 'tool', 'timeout_seconds', 'pcm_md5'},
                    'Unknown FLAC conversion option')
        else:
            import native_glb_motion as motion
            tools = {'runner_sha256': digest(motion.RUNNER), 'selector_sha256': digest(Path(motion.__file__))}
            if 'collision_hulls' in spec:
                collision = target.get('android', {}).get('collision', {})
                require(kind == 'StaticMesh' and isinstance(spec['collision_hulls'], list) and spec['collision_hulls']
                        and collision.get('convex_hulls') == len(spec['collision_hulls'])
                        and collision.get('trace') != 'CTF_USE_COMPLEX_AS_SIMPLE',
                        'A UCX conversion must be paired with the exact native collision profile')
            elif kind == 'StaticMesh' and 'android' in target:
                require(target['android']['collision']['convex_hulls'] == 0,
                        'GLB collision delivery needs explicit original UCX node bindings')
        tool = pinned_file(spec['tool']['path'], spec['tool']['sha256'])
        require(str(tool) == spec['tool']['path'], 'Only a local exact conversion tool can be used')
        timeout = spec.get('timeout_seconds')
        require(timeout is None or type(timeout) in (float, int) and math.isfinite(timeout) and timeout > 0,
                'The authorized timeout must be a positive number')
    if adapter == 'glb.image/1':
        require(set(spec) == {'adapter', 'image'}, 'Select the original, not replacement texture data')
    return {'original': original, 'conversion': spec, 'asset_class': kind, 'scope': scope,
            'settings': target['settings'], 'worker_sha256': digest(Path(__file__)), **tools}


def derive(entry, target, source, directory, scope, retain_json):
    original = {key: entry[key] for key in ('namespace', 'revision', 'resource', 'size', 'mime', 'sha256')}
    original['path'] = str(source)
    request = conversion_request(original, target, scope)
    spec = target['conversion']
    adapter = spec['adapter']
    owner = directory / ('derived_' + fingerprint(request)[:28])
    require(owner.resolve() == owner and digest(source) == original['sha256'],
            'Original bytes or private conversion location changed')
    if not owner.exists():
        with tempfile.TemporaryDirectory(prefix='.convert-', dir=directory) as work:
            scratch = Path(work)
            prepared = scratch / 'ready'
            prepared.mkdir()
            if adapter == 'glb.fbx/1':
                import native_glb_motion as motion
                result, proof = motion.export(source, request, scratch, prepared)
            elif adapter == 'flac.pcm-wav/1':
                snapshot = scratch / 'original.flac'
                shutil.copyfile(source, snapshot)
                require(digest(snapshot) == original['sha256'], 'FLAC source changed during snapshot')
                result = prepared / 'decoded.wav'
                args = [spec['tool']['path'], '--decode', '--silent', '--output-name=' + str(result), str(snapshot)]
                with (prepared / 'conversion.log').open('xb') as log:
                    try:
                        status = subprocess.run(args, cwd=scratch, stdin=subprocess.DEVNULL, stdout=log,
                                                stderr=subprocess.STDOUT, timeout=spec.get('timeout_seconds'))
                    except subprocess.TimeoutExpired as exc:
                        raise ValueError('The local FLAC decoder did not finish in its allowance') from exc
                require(status.returncode == 0 and result.is_file() and not result.is_symlink(),
                        'The pinned FLAC decoder failed to export a regular WAV')
                proof = pcm_proof(snapshot, result, spec)
                require(digest(snapshot) == original['sha256'], 'The original FLAC snapshot was modified')
            else:
                data, offset = glb(source)
                if adapter == 'glb.image/1':
                    proof = original_image(source, data, offset, spec['image'], prepared)
                    result = prepared / proof['filename']
                    require(digest(result) == proof['sha256'], 'Embedded image changed during extraction')
                else:
                    value, proof = original_material(source, data, offset, spec, scope)
                    result = prepared / 'material.json'
                    retain_json(value, result)
            require(request == conversion_request(original, target, scope) and digest(source) == original['sha256'],
                    'Original source, converter or authored settings changed')
            with result.open('r+b') as out:
                os.fsync(out.fileno())
            output = {'filename': result.name, 'sha256': digest(result), 'size': result.stat().st_size}
            require(output['size'] > 0, 'Empty conversion output')
            data = {'schema': 'noworld.derived-native-input/1', 'request': request, 'output': output,
                    'observed': proof, 'native_import_verified': False, 'installer_grant': False}
            retain_json(data, prepared / 'conversion.json')
            try:
                prepared.rename(owner)
            except FileExistsError:
                pass  # Validate the concurrent publication below, never replace it.
    manifest = owner / 'conversion.json'
    require(not manifest.is_symlink(), 'Conversion receipt cannot be a symbolic link')
    receipt, stamp = read(manifest)
    output = receipt['output']
    require(receipt.get('schema') == 'noworld.derived-native-input/1' and receipt['request'] == request and
            receipt.get('installer_grant') is False and receipt.get('native_import_verified') is False and
            sha(output['sha256']) and output['filename'] in ('image.png', 'image.jpg', 'decoded.wav',
                                                            'material.json', 'selected.fbx'),
            'A different source, converter or output owns this receipt')
    path = owner / output['filename']
    require(path.is_file() and not path.is_symlink() and path.stat().st_size == output['size'] > 0 and
            digest(path) == output['sha256'] and digest(source) == original['sha256'],
            'Retained derived input or original bytes changed')
    if adapter == 'glb.fbx/1':
        import native_glb_motion as motion
        require(output['filename'] == 'selected.fbx', 'The selected geometry is not the derived FBX')
        motion.confirm(source, request, path, receipt['observed'])
    elif adapter == 'flac.pcm-wav/1':
        require(output['filename'] == 'decoded.wav' and pcm_proof(source, path, spec) == receipt['observed'],
                'Source sample identity changed on reopening')
    else:
        data, offset = glb(source)
        if adapter == 'glb.image/1':
            observed = original_image(source, data, offset, spec['image'])
            require(observed == receipt['observed'] and output == {key: observed[key] for key in output},
                    'The retained image is not the selected embedded original')
        else:
            value, observed = original_material(source, data, offset, spec, scope)
            require(output['filename'] == 'material.json' and value == read(path)[0] and observed == receipt['observed'],
                    'Retained material differs from original parameters')
    return ({'path': str(path), 'sha256': output['sha256']},
            {'path': str(manifest), 'sha256': stamp, 'original': original}, receipt['observed'])


def validate_texture_bindings(imports, links):
    for bindings in links:
        for claim in bindings.values():
            rows = [row for row in imports['assets'] if row['relative_path'] == claim['relative_path'] and
                    row['kind'] == 'Texture2D']
            require(len(rows) == 1 and rows[0]['source']['sha256'] == claim['sha256'] and
                    rows[0]['settings']['srgb'] is claim['srgb'],
                    'A material texture does not match the exact retained image and channel encoding')
