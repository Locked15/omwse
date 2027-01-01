"""Portable integration check of the actual host with synthetic external processes."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
source = root / 'tests/native/launcher_fixture.rs'
module = {'win32': 'dialogue.dll', 'darwin': 'libdialogue.dylib'}.get(sys.platform, 'libdialogue.so')
with tempfile.TemporaryDirectory(prefix='OMWSE test ') as folder:
    game = Path(folder) / 'OpenMW 0.52'
    channel = game / 'OMWSE'
    channel.mkdir(parents=True)
    host = game / 'OMWSE.exe'
    shutil.copy2(sys.argv[1], host)
    (channel / 'dialogue.enabled').write_bytes(b'v1\n')

    def build(kind, output):
        subprocess.run(['rustc', '--edition', '2024', '--crate-type', kind, source, '-o', output],
                       cwd=game, check=True)

    build('bin', game / 'openmw.exe')
    shutil.copy2(game / 'openmw.exe', game / 'openmw-launcher.exe')
    build('cdylib', channel / module)
    (game / "MyGUIEngine.dll").touch()
    (game / 'openmw.cfg').write_text('original')
    argv = [host]
    subprocess.run(argv, cwd=folder, check=True, timeout=8)
    assert (game / 'finished').read_text() == 'ok'
    assert (game / 'openmw.cfg').read_text() == 'original'
    assert not list(channel.glob('*.game')) and not list(channel.glob('*.ready'))
    assert not list(channel.glob('transactions-*'))
    unrelated = channel / 'transactions-unrelated'
    unrelated.mkdir()
    (channel / 'nonempty').touch()
    subprocess.run(argv, cwd=folder, check=True, timeout=8)
    assert unrelated.is_dir()
    retained, = channel.glob('transactions-*/keep')
    assert retained.read_text() == 'retained'
    marker = channel / 'session.active'
    assert not marker.exists()
    marker.write_bytes(b'other')
    assert subprocess.run(argv, cwd=folder, timeout=5).returncode != 0
    assert marker.read_bytes() == b'other'
    print('Detached process, profile selection, session cleanup and conflict checks passed')
