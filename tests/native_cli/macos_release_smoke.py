"""Certify a real macOS player template with the direct C++ platform exporter.

All Project, registry, and distribution paths are disposable.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
import zlib

from release_player_smoke import launch_player, smoke_receipt_path, write_smoke_receipt


cli, archive, repository = (Path(item).resolve() for item in sys.argv[1:4])
evidence_path = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else None
receipt_path = smoke_receipt_path()


def png(size=1):
    def chunk(kind, body):
        return (struct.pack('>I', len(body)) + kind + body +
                struct.pack('>I', zlib.crc32(kind + body)))

    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress((b'\x00' + b'\x23\x33\x99\xff' * size) * size)) +
            chunk(b'IEND', b''))


with tempfile.TemporaryDirectory(prefix='noveltea-native-macos-release-') as temporary:
    root = Path(temporary)
    project = root / 'project'
    shutil.copytree(repository / 'tests/fixtures/native-platform-export-web', project)
    for name in ('app-icon', 'backdrop', 'backdrop-fr'):
        image = project / 'assets/images' / f'{name}.png'
        image.parent.mkdir(parents=True, exist_ok=True)
        image.write_bytes(png(1024 if name == 'app-icon' else 1))
    for name in ('body', 'alternate'):
        font = project / 'assets/fonts' / f'{name}.ttf'
        font.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(repository / 'engine/assets/system/fonts/LiberationSans.ttf', font)
    audio = project / 'assets/audio/theme.wav'
    audio.parent.mkdir(parents=True, exist_ok=True)
    audio.write_bytes(b'RIFF' + struct.pack('<I', 36) + b'WAVEfmt ' +
                      struct.pack('<IHHIIHH', 16, 1, 1, 8000, 16000, 2, 16) +
                      b'data' + struct.pack('<I', 0))
    startup = project / 'assets/scripts/startup.lua'
    startup.parent.mkdir(parents=True, exist_ok=True)
    startup.write_text('fixture_started = true\n')

    with tarfile.open(archive, 'r:gz') as source:
        descriptor_name = next(name for name in source.getnames()
                               if name == 'template.json' or name.endswith('/template.json'))
        descriptor = json.loads(source.extractfile(descriptor_name).read())
    assert descriptor['platform'] == 'macos' and descriptor['architecture'] == 'arm64'
    manifest_path = project / 'project.yaml'
    manifest = manifest_path.read_text()
    manifest = manifest.replace('id: canonical-web', 'id: canonical-macos')
    manifest = manifest.replace('includeDebugSymbols: false', 'includeDebugSymbols: true')
    manifest = manifest.replace('buildFlavor: debug',
                                'buildFlavor: ' + descriptor['buildFlavor'] +
                                '\n      playerVariant: ' + descriptor['playerVariant'])
    source_profile = (
        '      target: web\n      architecture: wasm32\n'
        '      packageAccess: web-fetch\n      web:\n'
        '        artifact: directory-zip\n        threaded: true\n'
        '        pwa: true\n        display: standalone\n'
        '        basePath: /\n        serviceWorker: offline'
    )
    target_profile = (
        '      target: macos\n      architecture: arm64\n'
        '      packageAccess: bundle-resource\n      desktop:\n'
        '        artifact: app-bundle\n        executableName: game'
    )
    assert source_profile in manifest, 'The current-format Project fixture changed.'
    manifest = manifest.replace(source_profile, target_profile)
    manifest_path.write_text(manifest)

    environment = {
        **os.environ,
        'NOVELTEA_TEMPLATE_REGISTRY_ROOT': str(root / 'registry'),
        'NOVELTEA_USER_CONFIG_ROOT': str(root / 'user'),
        'HOME': str(root),
        'NOVELTEA_PLAYER_HEADLESS_ERRORS': '1',
    }

    def invoke(*args):
        # This lane certifies the native C++ exporter itself. Keep the
        # platform publication in the invoking process rather than routing
        # through the separate daemon/disposable-worker certification path.
        command = [str(cli), '--no-daemon', '--json', *map(str, args)]
        done = subprocess.run(command, cwd=root, env=environment, capture_output=True,
                              text=True, timeout=240)
        assert done.stdout, (command, done.stderr)
        response = json.loads(done.stdout)
        assert done.returncode == 0 and response['success'], (command, response, done.stderr)
        return response

    token = invoke('platform', 'template', 'install', archive)['id']
    output = root / 'Tea Fixture 茶.app'
    arguments = ('--project', project, 'platform', 'export', '--profile',
                 'canonical-macos', '--template', token, '--output', output,
                 '--allow-untrusted-template', '--allow-localization-warnings')
    # The system-owned /var alias is allowed, but a symlink below the trusted
    # temporary root must still be rejected before preflight or publication.
    real_parent = root / 'real-output-parent'
    real_parent.mkdir()
    linked_parent = root / 'linked-output-parent'
    linked_parent.symlink_to(real_parent, target_is_directory=True)
    unsafe_args = list(arguments)
    unsafe_args[unsafe_args.index('--output') + 1] = linked_parent / 'unsafe.app'
    refused = subprocess.run([str(cli), '--no-daemon', '--json',
                              *map(str, unsafe_args), '--check'], cwd=root,
                             env=environment, capture_output=True, text=True, timeout=240)
    assert refused.returncode == 4 and not refused.stderr, refused
    assert json.loads(refused.stdout)['diagnostics'][0]['code'] == (
        'platform-output-symlink-forbidden'), refused.stdout
    assert not (real_parent / 'unsafe.app').exists()
    assert invoke(*arguments, '--check')['success']
    assert not output.exists(), 'Read-only macOS export check published a bundle.'
    published = invoke(*arguments)
    assert published['deployment']['target'] == 'macos'
    assert not published['signingApplied']
    executable = output / 'Contents/MacOS/game'
    assert executable.is_file() and executable.stat().st_mode & 0o111
    assert (output / 'Contents/Resources/game.ntpkg').is_file()
    assert (output / 'Contents/Resources/player.json').is_file()
    assert (output / 'Contents/Resources/AppIcon.icns').read_bytes()[:4] == b'icns'
    info = output / 'Contents/Info.plist'
    assert info.is_file() and b'CFBundleIdentifier' in info.read_bytes()
    assert Path(published['symbolArchivePath']).is_file()
    subprocess.run(['plutil', '-lint', str(info)], check=True, capture_output=True)
    dependencies = subprocess.run(['otool', '-L', str(executable)], check=True,
                                  capture_output=True, text=True, timeout=30)
    assert not re.search(r'/Users/|/tmp/|/build/', '\n'.join(dependencies.stdout.splitlines()[1:]))
    manifest_artifact = next(
        (item for item in published['artifacts'] if item['kind'] == 'manifest'), None)
    assert manifest_artifact is not None, published
    manifest_file = Path(manifest_artifact['path'])
    # Platform publication resolves the verified macOS /var -> /private/var
    # system alias while preserving rejection of user-controlled symlinks.
    assert manifest_file.resolve() == (root / 'Tea Fixture 茶-export-manifest.json').resolve(), (
        manifest_artifact)
    assert manifest_file.is_file(), (manifest_artifact, sorted(p.name for p in root.iterdir()))
    manifest = json.loads(manifest_file.read_text())
    assert manifest['deployment']['target'] == 'macos'
    # The macOS /var alias must not make ordinary sources appear unsafe, but
    # actual symlinks inside the Project must still be rejected before publishing.
    alternate_font = project / 'assets/fonts/alternate.ttf'
    original_font = alternate_font.read_bytes()
    original_package = (output / 'Contents/Resources/game.ntpkg').read_bytes()
    alternate_font.unlink()
    alternate_font.symlink_to('body.ttf')
    try:
        unsafe_source = subprocess.run(
            [str(cli), '--no-daemon', '--json', *map(str, arguments), '--force'],
            cwd=root, env=environment, capture_output=True, text=True, timeout=240)
        assert unsafe_source.stdout.strip(), (
            'Unsafe source export returned no structured CLI response',
            unsafe_source.returncode, unsafe_source.stderr)
        unsafe_result = json.loads(unsafe_source.stdout)
        assert unsafe_source.returncode != 0 and any(
            item['code'] == 'native.runtime.physical'
            for item in unsafe_result['diagnostics']), (unsafe_result, unsafe_source.stderr)
        assert (output / 'Contents/Resources/game.ntpkg').read_bytes() == original_package
    finally:
        alternate_font.unlink()
        alternate_font.write_bytes(original_font)
    files = {item['path']: item for item in manifest['files']}
    assert files and 'Contents/MacOS/game' in files
    with zipfile.ZipFile(root / 'Tea Fixture 茶.zip') as zipped:
        assert zipped.testzip() is None
        assert set(zipped.namelist()) == {f'{output.name}/{name}' for name in files}
        for name, item in files.items():
            data = (output / name).read_bytes()
            assert hashlib.sha256(data).hexdigest() == item['sha256']
            assert len(data) == item['size']
            assert zipped.read(f'{output.name}/{name}') == data

    canonical_evidence = os.environ.get('NOVELTEA_CANONICAL_EVIDENCE_OUTPUT')
    if canonical_evidence:
        subprocess.run(['node', str(repository / 'scripts/native-canonical-export-evidence.mjs'),
                        '--archive', str(archive), '--export', str(output),
                        '--project', str(project), '--evidence', canonical_evidence], check=True)

    unrelated = root / 'Unrelated working directory'
    unrelated.mkdir()
    launch_player(executable, unrelated, environment)
    # LaunchServices must accept the assembled app too (not just a raw binary).
    opened = subprocess.run(['open', '-n', str(output)], cwd=unrelated,
                            capture_output=True, text=True, timeout=30)
    assert opened.returncode == 0, opened.stderr
    # open's return code alone does not prove LaunchServices started the player.
    # Resolve the system /var alias and match only this disposable executable.
    paths = sorted({str(executable.absolute()), str(executable.resolve())})
    pattern = '^(' + '|'.join(map(re.escape, paths)) + ')($| )'
    try:
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            lookup = subprocess.run(['pgrep', '-f', pattern], capture_output=True, text=True)
            if lookup.returncode == 0 and lookup.stdout.strip():
                time.sleep(.25)
                assert subprocess.run(['pgrep', '-f', pattern], capture_output=True).returncode == 0
                break
            time.sleep(.25)
        else:
            raise AssertionError('LaunchServices did not start the finalized application')
    finally:
        subprocess.run(['pkill', '-f', pattern], capture_output=True, check=False)
        deadline = time.monotonic() + 10
        while subprocess.run(['pgrep', '-f', pattern], capture_output=True).returncode == 0:
            assert time.monotonic() < deadline, 'LaunchServices player did not terminate'
            time.sleep(.1)

    dmg_export = invoke(*arguments, '--force', '--dmg')
    assert any(item['kind'] == 'dmg' for item in dmg_export['artifacts'])
    dmg = root / 'Tea Fixture 茶.dmg'
    assert dmg.is_file()
    subprocess.run(['hdiutil', 'verify', str(dmg)], check=True, capture_output=True,
                   timeout=120)

    # Ad-hoc signing tests the real host codesign/verify hooks without a
    # production developer identity, Apple credentials, or notarization.
    config_path = root / 'signing-config.json'
    invoke('platform', 'config', 'init', config_path)
    configuration = json.loads(config_path.read_text())
    configuration['signing'] = {'macos': {'identity': '-'}}
    config_path.write_text(json.dumps(configuration, indent=2) + '\n')
    signed = invoke(*arguments, '--force', '--sign', '--config', config_path)
    assert signed['signingApplied']
    assert not dmg.exists(), 'Disabled DMG must retire the prior DMG.'
    assert (root / 'Tea Fixture 茶-signing-report.json').is_file()
    subprocess.run(['codesign', '--verify', '--deep', '--strict', str(output)],
                   check=True, capture_output=True)
    assert (output / 'Contents/_CodeSignature/CodeResources').is_file()
    assert manifest_file.is_file(), 'Signed macOS export lost its manifest sidecar.'
    manifest = json.loads(manifest_file.read_text())
    assert any('CodeSignature' in item['path'] for item in manifest['files'])
    launch_player(output / 'Contents/MacOS/game', unrelated, environment)

    # A later unsigned --force must retire the now-obsolete signing report.
    invoke(*arguments, '--force')
    assert not (root / 'Tea Fixture 茶-signing-report.json').exists()
    assert not list(root.glob('Tea Fixture 茶.app.previous-*'))
    assert not list(root.glob('Tea Fixture 茶.app.noveltea-publication-transaction.json'))
    write_smoke_receipt(receipt_path, 'macos',
                        ['macos-native-launch', 'macos-launchservices-launch'],
                        'Native CLI finalized unsigned and ad-hoc signed app bundles reached the gameplay loop; LaunchServices started the unsigned application from a Unicode/space path.',
                        'tests/native_cli/macos_release_smoke.py')
    if evidence_path:
        evidence_path.parent.mkdir(parents=True, exist_ok=True)
        evidence_path.write_text(json.dumps({
            'target': 'macos-arm64',
            'template': archive.name,
            'templateToken': token,
            'nativeUnsignedBundle': True,
            'bundleZipReadback': True,
            'directLaunch': True,
            'launchServicesLaunch': True,
            'adHocCodesignVerified': True,
            'signingReportRetired': True,
            'dmgGeneratedAndVerified': True,
            'dmgRetired': True,
            'productionNotarization': False,
            'files': len(files),
        }, indent=2) + '\n')
    print(f'Native macOS release export certified: {len(files)} files, '
          'direct/LaunchServices launch, ad-hoc signing/verification, rollback-safe retirement.')
