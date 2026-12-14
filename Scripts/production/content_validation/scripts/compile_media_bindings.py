"""Bind actual imported recordings and independently authored timed text / face tracks."""
import hashlib
import math
from pathlib import Path
import re
import struct
import wave

from compile_definitions import pinned_file, read
from validate import array, obj, require


TYPES = {
    'narrative_presentation': 'OGNarrativePresentationDefinition',
    'presentation_sequence': 'OGNativePresentationSequenceDefinition',
    'score': 'OGAdaptiveScoreDefinition',
    'native_presentation': 'OGNativePresentationDefinition',
}


def one(rows, **fields):
    matches = [row for row in rows if all(row.get(k) == v for k, v in fields.items())]
    require(len(matches) == 1, 'Media must resolve exactly one native route: ' + str(fields))
    return matches[0]


def native_time(seconds):
    return struct.unpack('f', struct.pack('f', seconds))[0]


def timestamp(token):
    parts = re.fullmatch(r'(\d{2,}):([0-5]\d):([0-5]\d),(\d{3})', token)
    require(parts is not None, 'Expected a SubRip timestamp')
    h, m, s, ms = map(int, parts.groups())
    return ((h * 60 + m) * 60 + s) * 1000 + ms


def captions(spec, frames, rate, pins):
    require(set(spec) == {'source', 'speaker', 'closed_caption'} and
            type(spec['closed_caption']) is bool and isinstance(spec['speaker'], str) and
            '\0' not in spec['speaker'], 'Explicit caption source, speaker and accessibility role required')
    source = spec['source']
    path = pinned_file(source['path'], source['sha256'])
    pins[str(path)] = source['sha256']
    text = path.read_text(encoding='utf-8-sig')
    require(text.strip() and '\0' not in text, 'A complete UTF-8 subtitle file is required')
    cues = []
    previous_end = 0
    for block in re.split(r'\n[ \t]*\n+', text.strip('\n')):
        lines = block.split('\n')
        require(len(lines) >= 3 and lines[0].isdigit(), 'Incomplete SubRip cue')
        times = lines[1].split(' --> ')
        require(len(times) == 2, 'Expected explicit SubRip start and end')
        start, end = map(timestamp, times)
        body = '\n'.join(lines[2:])
        require(previous_end <= start < end and end * rate <= frames * 1000 and body.strip() and
                native_time(start / 1000) < native_time(end / 1000) and
                not re.search(r'</?[a-zA-Z][^>]*>|\{\\', body),
                'Only ordered, non-overlapping plain text within the actual waveform is supported')
        cues.append({'Text': body, 'Speaker': spec['speaker'], 'bClosedCaption': spec['closed_caption'],
                     'StartSeconds': start / 1000, 'DurationSeconds': (end - start) / 1000})
        previous_end = end
    return cues


def speech_tracks(rows, frames, rate):
    tracks = []
    seen = set()
    for track in array(rows, 'speech shapes'):
        name = track['morph']
        require(set(track) == {'morph', 'keys'} and isinstance(name, str) and name.strip() and
                '\0' not in name and name.casefold() not in seen | {'none'}, 'Duplicate or invalid speech morph')
        seen.add(name.casefold())
        keys = []
        last = -1
        for key in array(track['keys'], 'speech keys'):
            frame, weight = key['frame'], key['weight']
            require(set(key) == {'frame', 'weight'} and type(frame) is int and 0 <= frame <= frames and
                    type(weight) in (float, int) and math.isfinite(weight) and 0 <= weight <= 1 and
                    native_time(frame / rate) > last, 'Speech keys must retain distinct, valid source timing and weight')
            last = native_time(frame / rate)
            keys.append({'SourceSeconds': frame / rate, 'Weight': weight})
        require(keys, 'No authored speech keys')
        tracks.append({'MorphTarget': name, 'Keys': keys})
    return tracks


def target_event(definition, row, frames, rate):
    system = definition['system']
    properties = definition['properties']
    selector = obj(row['selector'], 'native route selector')
    if system == 'narrative_presentation':
        require(set(selector) == {'CueId', 'SpokenLanguage', 'SpeakerIdentity', 'VoiceFamily'} and
                all(isinstance(value, str) for value in selector.values()), 'Use the exact speaker and language variant')
        cue = one(properties['Cues'], **selector)
        original = row['transcript']
        require(isinstance(original, str) and original.strip() and '\0' not in original,
                'The exact original spoken text is required')
        stamp = hashlib.sha256(original.encode('utf-8')).hexdigest()
        require(cue.get('TranscriptSha256', stamp) == stamp and not cue.get('SpeechShapes'),
                'A media binding cannot replace prior text or alignment')
        cue['TranscriptSha256'] = stamp
        cue['SpeechShapes'] = speech_tracks(row.get('speech_shapes', []), frames, rate)
        return cue.setdefault('Voice', {'Category': 'Voice'})
    require('speech_shapes' not in row and 'transcript' not in row,
            'Speech alignment requires the native discourse clock')
    if system == 'native_presentation':
        require(not selector, 'Backdrop audio has a single route')
        return properties['Audio']
    rule = one(properties['Rules'], RuleId=selector['RuleId'])
    if system == 'score':
        require(set(selector) == {'RuleId'}, 'Expected an exact score rule')
        return rule.setdefault('Audio', {'Category': 'Music'})
    require(set(selector) == {'RuleId', 'CueId', 'channel'} and selector['channel'] in ('Audio', 'PrivacyAudio'),
            'Select the original sequence cue and its explicit presentation channel')
    cue = one(rule['AudioCues'], CueId=selector['CueId'])
    require(selector['channel'] != 'PrivacyAudio' or cue.get('bPrivacySensitive') is True,
            'A privacy alternative requires a privacy-sensitive original')
    return cue[selector['channel']]


def bind_media(plan, imports, spec, shared_imports=None):
    path = pinned_file(spec['path'], spec['sha256'])
    sheet, stamp = read(path)
    require(stamp == spec['sha256'] and sheet['schema'] == 'noworld.native-media-bindings/1' and
            sheet['package_id'] == plan['package_id'] and type(sheet['version']) is int and
            sheet['version'] == plan['version'], 'Media source differs from its owning package')
    pins = {str(path): stamp}
    evidence = []
    for row in array(sheet['bindings'], 'media bindings'):
        require(set(row) <= {'system', 'definition_id', 'selector', 'wave', 'wave_sha256',
                             'wave_package', 'wave_version', 'original_flac_sha256',
                             'captions', 'speech_shapes', 'transcript'}, 'Unknown media binding property')
        system = row['system']
        require(system in TYPES, 'Unsupported native audio consumer')
        definition = one(plan['definitions'], definition_id=row['definition_id'], system=system,
                         native_class='/Script/OfflineGame.' + TYPES[system])
        library = imports
        if 'wave_package' in row or 'wave_version' in row:
            owner = row.get('wave_package')
            require(isinstance(owner, str) and owner in (shared_imports or {}) and
                    type(row.get('wave_version')) is int and row['wave_version'] == shared_imports[owner]['version'],
                    'Shared recording requires an exact declared package revision in the same project')
            library = shared_imports[owner]
        require(library is not None, 'Media must resolve to an actual imported SoundWave')
        asset = one(library['assets'], kind='SoundWave', relative_path=row['wave'])
        source = asset['source']
        lineage = {}
        if 'original_flac_sha256' in row:
            from native_source_conversion import pcm_proof
            conversion = asset['conversion']
            recording = conversion['original']
            require(recording['mime'] == 'audio/flac' and recording['sha256'] == row['original_flac_sha256'],
                    'Timed media does not belong to this original FLAC')
            for item in (conversion, recording):
                item_path = pinned_file(item['path'], item['sha256'])
                require(pins.setdefault(str(item_path), item['sha256']) == item['sha256'],
                        'Conflicting original media or conversion receipt')
            proof, stamp = read(Path(conversion['path']))
            require(stamp == conversion['sha256'] and proof['request']['original'] == recording and
                    proof['output']['sha256'] == source['sha256'] and
                    proof['request']['conversion']['adapter'] == 'flac.pcm-wav/1' and
                    pcm_proof(Path(recording['path']), pinned_file(source['path'], source['sha256']),
                              proof['request']['conversion']) == proof['observed'],
                    'The original recording and converted audio no longer share the exact same clock and samples')
            lineage = {'original_flac_sha256': recording['sha256'], 'conversion_sha256': stamp}
        require(('wave_sha256' in row or lineage) and row.get('wave_sha256', source['sha256']) == source['sha256'],
                'Alignment belongs to a different recording')
        original = pinned_file(source['path'], source['sha256'])
        require(pins.setdefault(str(original), source['sha256']) == source['sha256'],
                'Shared recording has conflicting original source digests')
        try:
            with wave.open(str(original), 'rb') as audio:
                rate, frames = audio.getframerate(), audio.getnframes()
                require(frames > 0 and rate > 0, 'Empty waveform')
                audio.setpos(frames - 1)
                require(len(audio.readframes(1)) == audio.getsampwidth() * audio.getnchannels(),
                        'Truncated waveform')
        except (wave.Error, EOFError) as error:
            raise ValueError('A readable PCM WAV is required') from error
        event = target_event(definition, row, frames, rate)
        package = library['output_root'] + '/' + row['wave']
        native = package + '.' + package.rsplit('/', 1)[1]
        require(not event.get('Sound') and not event.get('SoftSound') and not event.get('Captions'),
                'A media binding cannot shadow existing sound or captions')
        event['SoftSound'] = native
        if 'captions' in row or system == 'narrative_presentation':
            require(asset['settings']['looping'] is False and asset['settings']['pitch'] == 1,
                    'Timed voice and caption bindings require an unmodified single-pass clock')
        if 'captions' in row:
            event['Captions'] = captions(row['captions'], frames, rate, pins)
        evidence.append({'system': system, 'definition_id': row['definition_id'], 'selector': row['selector'],
                         'wave_package': library['package_id'], 'wave_version': library['version'],
                         'asset': native, 'wave_sha256': source['sha256'], 'frames': frames, 'sample_rate': rate,
                         'captions': len(event.get('Captions', [])), **lineage})
    require(evidence, 'Empty media binding stage')
    for filename, stamp in pins.items():
        pinned_file(filename, stamp)
        source = {'path': filename, 'sha256': stamp}
        if source not in plan['sources']:
            plan['sources'].append(source)
    return evidence
