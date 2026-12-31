"""One disposable CrossOver profile for the integrated MyGUI trial."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
LAB = Path.home() / 'Applications/HarnessLab'
CX = Path('/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin')
STOCK = 'f897f1e38f6ddd5bdcff9de15436a8fe145f2483e1983a67d603d992cad64e71'
MYGUI = '897acbf24b2763123f86fd67bca5d1fd2fcb5fc7bab8fc77ae9431f90c0376fe'
LIBRARY = 'MyGUIEngine.dll'
TRIAL = 'trial/' + LIBRARY
PRODUCTION = 'production/' + LIBRARY


def checked(path, directory=False):
    path = path.expanduser().absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise RuntimeError(f'Symbolic link refused: {path}')
    if not (path.is_dir() if directory else path.is_file() and path.stat().st_nlink == 1):
        raise RuntimeError(f'Missing or unsafe path: {path}')
    return path


def files(folder):
    for path in checked(folder, True).iterdir():
        if path.is_dir():
            yield from files(path)
        else:
            yield checked(path)


def sha(path):
    digest = hashlib.sha256()
    with checked(path).open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def inventory(folder):
    result = {}
    for path in files(folder):
        if path.suffix.casefold() in ('.exe', '.dll', '.xml'):
            key = path.relative_to(folder).as_posix().casefold()
            if key in result:
                raise RuntimeError(f'Ambiguous Windows filename: {key}')
            result[key] = sha(path)
    return result


def plugin_digest(folder, stock):
    manifest = checked(folder / 'SHA256SUMS')
    hashes = {}
    seen = set()
    for line in manifest.read_text(encoding='ascii').splitlines():
        match = re.fullmatch(r'([A-Fa-f0-9]{64})  ([A-Za-z0-9._/-]+)', line)
        if not match:
            raise RuntimeError('Invalid checksum entry')
        digest, member = match.groups()
        for part in member.split('/'):
            if (not part or part.endswith('.') or
                    re.fullmatch(r'(?i)(con|prn|aux|nul|com[1-9]|lpt[1-9])', part.split('.')[0])):
                raise RuntimeError('Unsafe relative path in checksum manifest')
        if member.casefold() in seen or sha(folder / member) != digest.lower():
            raise RuntimeError(f'Duplicate or incorrect artifact digest: {member}')
        seen.add(member.casefold())
        hashes[member] = digest.lower()
    members = {p.relative_to(folder).as_posix() for p in files(folder) if p != manifest}
    if members != hashes.keys() or not {'versions.txt', PRODUCTION, TRIAL} <= members:
        raise RuntimeError('Unexpected or incomplete integrated MyGUI artifact')
    versions = checked(folder / 'versions.txt').read_text(encoding='utf-8-sig').splitlines()
    if (len(versions) < 2 or not re.fullmatch(r'revision=[0-9a-fA-F]{40}', versions[0])
            or not re.fullmatch(r'MyGUIEngine\.dll=[a-fA-F0-9]{64}', versions[1])
            or versions[1].split('=', 1)[1].lower() != MYGUI
            or stock.get(LIBRARY.casefold()) != MYGUI or hashes[TRIAL] == MYGUI):
        raise RuntimeError('Unexpected MyGUI SDK baseline or unchanged trial library')
    return hashes[TRIAL], versions[0].split('=', 1)[1]


def manifest(line):
    path = LAB / 'manifest.txt'
    if path.exists() or path.is_symlink():
        checked(path)
    with path.open('a', encoding='utf-8') as output:
        print(line, file=output)


def stage_scene(scene, connector, poor):
    config = [f'user-data="C:\\{scene.name}"', 'data="../GameData"', 'data-local="."', 'data="./Ext"']
    data = checked(scene.parent / 'GameData', True)
    for game in ('Morrowind', 'Tribunal', 'Bloodmoon'):
        for field, suffix in (('content', 'esm'), ('fallback-archive', 'bsa')):
            item = checked(data / f'{game}.{suffix}')
            config.append(f'{field}={item.name}')
    # Only the standard PLAYER bridge and the two isolated test scripts.
    for rel in ('omwse.omwscripts', 'scripts/omwse/player.lua'):
        dest = scene / 'Ext' / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(checked(ROOT / 'openmw' / rel), dest)
    scripts = scene / 'scripts/omwse_native'
    scripts.mkdir(parents=True)
    for name in ('setup.lua', 'observe.lua'):
        shutil.copyfile(checked(ROOT / 'tests/native' / name), scripts / name)
    if poor:
        stage_poor_fixture(scripts)
    (scene / 'test.omwscripts').write_text(
        'GLOBAL: scripts/omwse_native/setup.lua\nPLAYER: scripts/omwse_native/observe.lua\n')
    config.extend(['content=omwse.omwscripts', 'content=test.omwscripts'])
    (scene / 'openmw.cfg').write_text('\n'.join(config) + '\n')
    shutil.copyfile(checked(connector / 'profiles/settings.cfg'), scene / 'settings.cfg')
    (scene / 'ShaderCache').mkdir()
    (scene / 'openmw.log').touch(exist_ok=False)


def stage_poor_fixture(scripts):
    # Only the two freshly staged scripts may differ from the normal scene.
    setup = checked(scripts / 'setup.lua')
    script = setup.read_text(encoding='utf-8')
    grant = "world.createObject('gold_001', 1000):moveInto(inventory)"
    if script.count(grant) != 1 or script.count('initial + 1000') != 2:
        raise RuntimeError('Unexpected allowance fixture')
    script = script.replace(grant, "if initial ~= 0 then return fail('nonzero_start') end")
    setup.write_text(script.replace('initial + 1000', 'initial'), encoding='utf-8')
    observer = checked(scripts / 'observe.lua')
    script = observer.read_text(encoding='utf-8')
    next_phase = "        phase = ({dialogue='travel1'"
    if script.count(next_phase) != 1:
        raise RuntimeError('Unexpected cancellation fixture')
    observer.write_text(script.replace(next_phase,
        "        if phase == 'cancel' then return finish() end\n" + next_phase), encoding='utf-8')


def install_trial(source, game, plugin, digest):
    if (game.parent != source.parent or not re.fullmatch(r'Native-\d{8}-\d{6}', game.name)
            or game.samefile(source)):
        raise RuntimeError('Expected an independent trial copy')
    target = checked(game / LIBRARY)
    if target.samefile(source / LIBRARY) or sha(target) != MYGUI:
        raise RuntimeError('Trial copy must contain the original, independent MyGUI library')
    temporary = game / 'OMWSE-trial.tmp'
    with checked(plugin / TRIAL).open('rb') as binary, temporary.open('xb') as copy:
        shutil.copyfileobj(binary, copy)
    if sha(temporary) != digest:
        raise RuntimeError('Staged MyGUI trial library failed verification')
    temporary.replace(target)


def stop_client(client):
    if client.poll() is not None:
        return
    client.send_signal(signal.SIGINT)
    try:
        client.wait(timeout=5)
    except subprocess.TimeoutExpired:
        client.terminate()
        try:
            client.wait(timeout=5)
        except subprocess.TimeoutExpired:
            client.kill()
            client.wait()


def run_game(game, scene, connector, client_args, bottle, env):
    win = 'C:\\' + game.name
    cfg = 'C:\\' + scene.name
    env.update(CX_GRAPHICS_BACKEND='d3dmetal', GALLIUM_DRIVER='d3d12',
               WGL_DISABLE_ERROR_DIALOGS='1', MESA_SHADER_CACHE_DIR=cfg + '\\ShaderCache')
    env.pop('OPENMW_DECOMPRESS_TEXTURES', None)
    wine = [CX/'wine', '--bottle', bottle, '--no-gui', '--dll', 'opengl32=n',
            '--workdir', win, win+'\\openmw.exe', '--replace', 'config', '--config', cfg,
            '--no-grab', '--skip-menu', '--start', 'Seyda Neen']
    log = scene / 'client.log'
    with log.open('xb') as out, (scene/'game.log').open('xb') as game_out:
        client = subprocess.Popen(client_args, cwd=connector, stdin=subprocess.DEVNULL,
                                  stdout=out, stderr=out, start_new_session=True)
        try:
            deadline = time.monotonic() + 10
            while b'Dialogue ready.' not in log.read_bytes():
                if client.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError('Offline dialogue client did not initialize')
                time.sleep(.05)
            subprocess.run(wine, cwd=game, env=env, stdin=subprocess.DEVNULL, stdout=game_out,
                           stderr=game_out, start_new_session=True, check=True)
            if client.poll() is not None:
                raise RuntimeError('Dialogue client exited early')
        finally:
            stop_client(client)


def launch(args):
    connector = checked(args.connector, True)
    executable = checked(connector / 'target/debug/harness')
    profile = checked(connector / 'profiles/offline.toml')
    plugin = checked(args.plugin, True)
    bottle = checked(LAB / 'Bottle', True)
    drive = checked(bottle / 'drive_c', True)
    source = checked(drive / 'OpenMW52', True)
    env = dict(os.environ, TMPDIR=str(checked(LAB / 'Temp', True)) + '/')
    uuid = subprocess.check_output([CX/'cxbottle', '--bottle', bottle, '--get-uuid'],
                                   env=env, text=True).strip()
    if not uuid or uuid != checked(LAB / 'bottle.uuid').read_text().strip():
        raise RuntimeError('Wrong lab bottle')
    stock = inventory(source)
    if (stock.get('openmw.exe') != STOCK or stock.get(LIBRARY.casefold()) != MYGUI
            or {'omwse.dll', 'omwsetrial.dll'} & stock.keys()
            or any(p.name.casefold() in ('harness', 'omwse') for p in source.iterdir())):
        raise RuntimeError('Expected the original OpenMW 0.52 runtime')
    digest, revision = plugin_digest(plugin, stock)
    expected = {**stock, LIBRARY.casefold(): digest}
    stamp = time.strftime('%Y%m%d-%H%M%S')
    game, scene = drive / ('Native-' + stamp), drive / ('Bench-native-' + stamp)
    scene.mkdir()
    manifest(f'Integrated test profile Bottle/drive_c/{scene.name} poor={args.poor} logs, shaders and hashes')
    game.mkdir()
    manifest(f'Integrated copy Bottle/drive_c/{game.name} revision={revision} stock={MYGUI} {TRIAL}={digest}')
    print(scene.name, game.name, flush=True)
    with (scene/'binaries.sha256').open('x') as out:
        for path, value in sorted(expected.items()):
            print(value, path, sep='  ', file=out)
    try:
        shutil.copytree(source, game, symlinks=True, dirs_exist_ok=True)
        if inventory(game) != stock:
            raise RuntimeError('Stock copy mismatch')
        install_trial(source, game, plugin, digest)
        channel = game / 'OMWSE'
        channel.mkdir()
        stage_scene(scene, connector, args.poor)
        with (channel / 'trial.txt').open('x', encoding='utf-8') as trial:
            trial.write('Darvame Hleran\nХочу поехать в Балмору.\n')
        if args.poor:
            (channel / 'poor.flag').touch(exist_ok=False)
        if inventory(source) != stock or inventory(game) != expected:
            raise RuntimeError('Pre-launch executable or library mismatch')
        run_game(game, scene, connector, [executable, 'dialogue', channel, profile], bottle, env)
    finally:
        if inventory(source) != stock or inventory(game) != expected:
            raise RuntimeError('Final executable or library mismatch')
    print(f'Verified {len(stock)} EXE/DLL/XML files, only the copied {LIBRARY} differs')
    subprocess.run([sys.executable, "-B", ROOT/"scripts/check_native_trial.py",
                    scene/"openmw.log", channel/"plugin.log", *(["--poor"] if args.poor else [])],
                   check=True)


if __name__ == '__main__':
    os.umask(0o077)
    signal.signal(signal.SIGHUP, signal.default_int_handler)
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plugin', required=True, type=Path)
    parser.add_argument('--poor', action='store_true', help='Check a zero-balance scene')
    parser.add_argument('--connector', required=True, type=Path)
    try:
        launch(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
