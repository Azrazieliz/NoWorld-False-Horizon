"""Cross-process ownership for native package authoring.

The launcher serializes requests, while the actual Editor worker separately
owns its output scope. A launcher that dies cannot release a live worker's
lock, and a delayed worker from a superseded request cannot enter the scope.
No source, asset, receipt or lock file is deleted during recovery.
"""
import hashlib
import os
import re
import uuid
from contextlib import contextmanager
from pathlib import Path


def scope_paths(project, native_root):
    project = Path(project).resolve(strict=True)
    if not re.fullmatch(r'/Game/NoWorld/Packages/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', native_root):
        raise ValueError('Invalid native production scope')
    directory = project.parent / 'Saved' / 'NativeDefinitionProduction'
    directory.mkdir(parents=True, exist_ok=True)
    if directory.resolve() != directory:
        raise ValueError('Native production locks cannot use a symlink alias')
    owner = '/'.join(native_root.split('/')[:5]).casefold()
    key = hashlib.sha256(owner.encode('utf-8')).hexdigest()
    return (directory / (key + '.lock'),
            directory / (key + '.worker.lock'),
            directory / (key + '.worker-token'))


@contextmanager
def _lock(path):
    if path.is_symlink():
        raise ValueError('Native production lock cannot be a symlink')
    with path.open('a+b') as handle:
        # Windows locks bytes from the current file position, not necessarily
        # byte zero. Always lock the same byte, even after an interrupted run.
        handle.seek(0)
        if os.name == 'nt':
            import msvcrt
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


@contextmanager
def claim_output(project, native_root):
    coordinator, _, _ = scope_paths(project, native_root)
    with _lock(coordinator):
        yield


@contextmanager
def claim_idle_worker(project, native_root):
    """Claim the worker slot before inspecting outputs or issuing a launch."""
    _, worker, token_path = scope_paths(project, native_root)
    with _lock(worker):
        yield token_path


def authorize_worker(token_path):
    """Called only while holding the worker slot and coordinator lock."""
    if token_path.is_symlink():
        raise ValueError('Native production token cannot be a symlink')
    token = uuid.uuid4().hex
    temporary = token_path.with_name(token_path.name + '.' + token + '.tmp')
    try:
        with temporary.open('x', encoding='ascii') as handle:
            handle.write(token)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary, token_path)
    finally:
        temporary.unlink(missing_ok=True)
    return token


@contextmanager
def claim_authorized_worker(project, native_root, token):
    """Held by the actual Editor process from admission through publication."""
    with claim_idle_worker(project, native_root) as token_path:
        if (not isinstance(token, str) or not re.fullmatch('[0-9a-f]{32}', token) or
                token_path.is_symlink() or not token_path.is_file() or
                token_path.read_text(encoding='ascii') != token):
            raise ValueError('Native production worker authorization is missing or superseded')
        yield
