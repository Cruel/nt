"""Exercise the unshipped C++ CLI only through a relocated public executable."""
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile
from sparse_fixture import with_distribution_notice

binary, source = map(Path, sys.argv[1:3])
compiler_identity = os.environ.get('NOVELTEA_TEST_COMPILER_IDENTITY', '')
source = source.resolve()
help_text = (source / 'tools/editor_tool/native_cli_help.txt').read_text()
version = (source / 'VERSION').read_text().strip()

with tempfile.TemporaryDirectory(prefix='noveltea-native-cli-') as temporary:
    root = Path(temporary)
    installed = root / binary.name
    shutil.copy2(binary, installed)
    shutil.copytree(binary.parent / 'assets/system', root / 'assets/system')
    runner_name = 'noveltea-engine-worker.exe' if os.name == 'nt' else 'noveltea-engine-worker'
    shutil.copy2(binary.parent / runner_name, root / runner_name)
    environment = {**os.environ, 'PATH': str(root), 'NOVELTEA_NO_DAEMON': '1'}

    def run(*args, cwd=root, timeout=60, input_text=None):
        return subprocess.run([str(installed), *args], cwd=cwd, env=environment,
                              capture_output=True, text=True, timeout=timeout, input=input_text)

    def envelope(*args, code=0, cwd=root, timeout=60):
        result = run('--json', *args, cwd=cwd, timeout=timeout)
        assert result.returncode == code, (args, result)
        assert result.stderr == '', result.stderr
        assert len(result.stdout.splitlines()) == 1, result.stdout
        value = json.loads(result.stdout)
        assert value['protocolVersion'] == 1
        assert value['exitCode'] == code
        assert value['success'] == (code == 0)
        return value

    result = run('--help')
    assert (result.returncode, result.stdout, result.stderr) == (0, help_text, '')
    assert envelope('--help')['help'] == help_text
    assert run('--version').stdout == version + '\n'
    assert envelope('--version')['version'] == version
    assert envelope('--version')['buildIdentity']

    help_header = help_text.split('\nCommands:\n', 1)[0] + '\nCommands:\n'
    help_global = '\nGlobal options:\n' + help_text.split('\nGlobal options:\n', 1)[1].split('\n\n', 1)[0] + '\n'
    commands_body = help_text.split('\nCommands:\n', 1)[1].split('\nGlobal options:\n', 1)[0]

    def expected_scoped_help(*prefix):
        matched = []
        include = False
        for line in commands_body.splitlines():
            if len(line) >= 3 and line.startswith('  ') and 'a' <= line[2] <= 'z':
                words = []
                for token in line.split():
                    if not ('a' <= token[0] <= 'z'):
                        break
                    words.append(token)
                include = len(prefix) <= len(words) and words[:len(prefix)] == list(prefix)
                if include:
                    matched.append(line)
            elif include and line.startswith('   '):
                matched.append(line)
            else:
                include = False
        return help_header + '\n'.join(matched) + '\n' + help_global

    for prefix, variants in [
        (('narrative',), [('narrative', '--help'), ('--help', 'narrative')]),
        (('platform', 'template'), [('platform', 'template', '--help'),
                                    ('--help', 'platform', 'template')]),
        (('narrative', 'validate'), [('narrative', 'validate', '--help'),
                                     ('--help', 'narrative', 'validate')]),
        (('validate',), [('validate', '--help'), ('--help', 'validate')]),
        (('comfyui', 'workflows'), [('comfyui', 'workflows', '--help')]),
        (('render',), [('render', '--help'), ('--help', 'render')]),
        (('render', 'stage'), [('render', 'stage', '--help'), ('--help', 'render', 'stage')]),
        (('capture', 'model'), [('capture', 'model', '--help'), ('--help', 'capture', 'model')]),
    ]:
        expected = expected_scoped_help(*prefix)
        for cli_args in variants:
            plain = run(*cli_args)
            assert (plain.returncode, plain.stdout, plain.stderr) == (0, expected, ''), (cli_args, plain)
            assert envelope(*cli_args)['help'] == expected
    trailing_json_help = run('narrative', '--help', '--json')
    assert trailing_json_help.returncode == 0 and trailing_json_help.stderr == ''
    assert json.loads(trailing_json_help.stdout)['help'] == expected_scoped_help('narrative')
    narrative_help = expected_scoped_help('narrative')
    assert len(re.findall(r'^  narrative [a-z]', narrative_help, re.MULTILINE)) == 5
    assert '[--readiness [--stage' in expected_scoped_help('narrative', 'validate')
    assert 'Normal project editing policy:' not in narrative_help
    assert 'validate [--working]' not in narrative_help
    print('Native CLI relocated help/version contracts passed.')

    for args, message in [
        ([], 'A command is required.'),
        (['--wat'], "Unknown global option '--wat'."),
        (['--project'], "Global option '--project' requires a project directory."),
        (['--json'], "Global option '--json' may be supplied only once."),
        (['--no-daemon', '--no-daemon'], "Global option '--no-daemon' may be supplied only once."),
        (['--help', '--version'], '--help and --version cannot be combined.'),
        (['--help', '--version', 'validate'], '--help and --version cannot be combined.'),
        (['--version', 'validate'], '--version does not accept a command path.'),
        (['validate', '--version'], '--version does not accept a command path.'),
        (['bogus', '--help'], "Unknown command path 'bogus'."),
        (['--help', 'bogus'], "Unknown command path 'bogus'."),
        (['narrative', 'bogus', '--help'], "Unknown command path 'narrative bogus'."),
        (['narrative', 'validate', 'extra', '--help'],
         "Unknown command path 'narrative validate extra'."),
        (['narrative', '--wat', '--help'], "Unknown command path 'narrative --wat'."),
        (['bogus'], "Unknown command path 'bogus'."),
        (['entity', 'inspect', 'rooms'], 'Usage: noveltea entity inspect <collection> <id> [--provenance]'),
        (['entity', 'inspect', 'bogus', 'room'], "Unknown collection 'bogus'."),
        (['entity', 'inspect', 'rooms', '../room'], "Invalid record ID '../room'."),
    ]:
        value = envelope(*args, code=2)
        assert value['diagnostics'] == [dict(code='CLI_USAGE', severity='error', path='/', message=message)]
    bad = run('--wat')
    assert bad.returncode == 2 and bad.stdout == ''
    assert bad.stderr == "[error] CLI_USAGE /: Unknown global option '--wat'.\nUnknown global option '--wat'.\n\n" + help_text
    public_section = help_text.split('\nCommands:\n', 1)[1].split('\nGlobal options:\n', 1)[0]
    public_paths = set(re.findall(r'^  ([a-z][a-z0-9-]*(?: [a-z][a-z0-9-]*)*)', public_section, re.MULTILINE))
    project_commands = {
        'validate', 'fmt', 'project create', 'project import', 'project export',
        'entity inspect', 'entity create', 'entity rename', 'entity delete',
        'usages', 'asset audit', 'asset inspect', 'asset import', 'stage import-gltf', 'localization sync',
        'localization view', 'localization reconcile', 'localization accept',
        'localization review', 'shaders compile', 'shaderc', 'texturec',
        'test run', 'test run-spec', 'test run-ui-spec', 'package export',
        'agent sync', 'repair project', 'media-tool check', 'daemon status', 'daemon stop', 'narrative validate', 'narrative context', 'narrative readiness', 'narrative metrics',
        'comfyui status', 'comfyui workflows', 'comfyui verify',
        'narrative coverage',
        'speech export', 'speech import', 'speech generate', 'speech generate-visemes',
        'speech validate',
    }
    render_commands = {'render status', 'render model', 'render stage', 'render composition',
                       'render animation', 'render layout', 'render room', 'render text-style',
                       'render material', 'render character', 'capture model', 'capture stage',
                       'review'}
    claimed_platform = {'comfyui run', 'platform profiles', 'platform export',
                        'platform template list', 'platform template inspect',
                        'platform template install', 'platform template remove',
                        'platform config init'}
    assert public_paths == project_commands | claimed_platform | render_commands
    # Syntax and platform availability are public contracts independent of
    # graphics capability. Linux pixel/readback witnesses live in focused_render.py.
    for command in render_commands - {'render status'}:
        result = envelope(*command.split(), code=2)
        assert result['diagnostics'][0]['code'] == 'CLI_USAGE' and 'render' not in result
    invalid = envelope('render', 'status', '--backend', 'invalid', code=2)
    assert invalid['diagnostics'][0]['code'] == 'CLI_USAGE'
    if sys.platform not in ('linux', 'win32', 'darwin'):
        unavailable = envelope('render', 'status', code=6)
        assert unavailable['renderStatus']['available'] is False
        assert unavailable['diagnostics'][0]['code'] == 'render.unsupported_platform'

    # One realistic authored fixture, then a small native-created Project for
    # repeated relocated/negative checks (avoid repeatedly parsing Feature Lab).
    feature_lab = source / 'tests/projects/feature-lab'
    # A valid semantic result with a missing publication token occurs when
    # Windows loses its USN epoch before native validation has repinned it.
    # Its read-only public command must retry against the recovered authority
    # and return exactly the same diagnostics, not exit 5.
    expected_validation = envelope('--project', str(feature_lab), 'validate', timeout=180)
    pin_recovery = subprocess.run(
        [str(installed), '--json', '--project', str(feature_lab), 'validate'],
        cwd=root, env={**environment, 'NOVELTEA_CLI_CERTIFICATION': '1',
                       'NOVELTEA_CLI_CERTIFICATION_UNPIN_ONCE': '1'},
        capture_output=True, text=True, timeout=180)
    assert pin_recovery.returncode == 0, pin_recovery
    assert pin_recovery.stderr == '', pin_recovery.stderr
    assert json.loads(pin_recovery.stdout) == expected_validation, pin_recovery.stdout
    feature = envelope('--project', str(feature_lab), 'entity', 'inspect', 'rooms',
                       'active-text-finish')
    assert feature['record']['label'] == 'Notice acknowledged'
    assert feature['record']['data']['stages'][0]['inline']['space'] == 'canvas-2d'
    assert 'anchors' not in feature['record']['data']
    # Project selection and JSON output work on either side of a command path.
    after = envelope('entity', 'inspect', 'rooms', 'active-text-finish', '--project',
                     str(feature_lab))
    assert after == feature
    between = envelope('entity', '--project', str(feature_lab), 'inspect', 'rooms',
                       'active-text-finish')
    assert between == feature
    mixed = run('entity', 'inspect', 'rooms', 'active-text-finish', '--project',
                str(feature_lab), '--json')
    assert mixed.returncode == 0 and mixed.stderr == ''
    assert json.loads(mixed.stdout) == feature

    created = root / 'created'
    new = envelope('project', 'create', str(created), '--name', 'Native CLI Test')
    assert new['projectRoot'] == str(created)
    assert (created / 'project.yaml').is_file()
    # Shader compilation is a real standalone C++ command, including its
    # variant parser and the native Project/source-generation admission path.
    shader = envelope('--project', str(created), 'shaders', 'compile', '--variant', 'glsl-330')
    assert shader['native']['ok'] and shader['native']['success']
    assert shader['native']['outputs'] == []
    assert envelope('--project', str(created), 'shaders', 'compile',
                    '--variant', 'invalid', code=2)['diagnostics'][0]['message'] == (
                        "Unknown shader variant 'invalid'.")
    assert envelope('--project', str(created), 'shaders', 'compile',
                    '--force-rebuild', '--force-rebuild', code=2)['diagnostics'][0]['message'] == (
                        "Option '--force-rebuild' may be supplied only once.")
    assert envelope('shaderc', code=2)['diagnostics'][0]['message'] == (
        "Raw 'shaderc' does not support NovelTea --json mode.")
    assert envelope('texturec', code=2)['diagnostics'][0]['message'] == (
        "Raw 'texturec' does not support NovelTea --json mode.")
    for command in [('test', 'run', 'first', 'second'),
                    ('test', 'run-spec', '--wrong'),
                    ('test', 'run-ui-spec', 'unexpected')]:
        assert envelope(*command, code=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    missing_input = run('--json', '--project', str(created), 'test', 'run-spec',
                        input_text='')
    assert missing_input.returncode == 2
    assert json.loads(missing_input.stdout)['diagnostics'][0]['code'] == 'CLI_USAGE'
    malformed_input = run('--json', '--project', str(created), 'test', 'run-ui-spec',
                          input_text='{broken')
    assert malformed_input.returncode == 2
    assert json.loads(malformed_input.stdout)['diagnostics'][0]['code'] == 'CLI_USAGE'
    # With a sealed compiler identity the native CLI now admits a cold Project
    # and reports its genuine missing-entrypoint compiler failure. Unsealed
    # candidates still reject runtime commands before Project admission.
    for command in [('test', 'run'), ('test', 'run', 'unknown')]:
        raw = run('--json', '--project', str(created), *command)
        assert raw.stderr == '', raw.stderr
        unprepared = json.loads(raw.stdout)
        assert raw.returncode == unprepared['exitCode'] in (4, 70), unprepared
        assert any(d['code'] in ('CLI_NATIVE_RUNTIME_COMPILER_UNBOUND',
                                 'native.runtime.preparation')
                   for d in unprepared['diagnostics']), unprepared
    assert envelope('--project', str(created), 'package', 'export', code=2)[
        'diagnostics'][0]['message'] == "package export requires '--output <path>'."
    missing_package = run('--json', '--project', str(created), 'package', 'export',
                          '--output', str(root / 'no-package.ntpkg'))
    assert missing_package.stderr == '', missing_package.stderr
    missing_result = json.loads(missing_package.stdout)
    assert missing_package.returncode == missing_result['exitCode'] in (4, 70)
    assert any(d['code'] in ('CLI_NATIVE_RUNTIME_COMPILER_UNBOUND',
                             'native.runtime.preparation') for d in missing_result['diagnostics'])
    envelope('--project', str(created), 'entity', 'create', 'rooms', 'witness-room')
    project = created
    inspect = ['entity', 'inspect', 'rooms', 'witness-room']
    value = envelope('--no-daemon', '--project', str(project), *inspect)
    assert value['collection'] == 'rooms' and value['id'] == 'witness-room'
    assert value['record']['data']['stages'] == [{'inline': {'id': 'default', 'space': 'canvas-2d', 'nodes': []}}]
    assert envelope(*inspect, cwd=project / 'records/rooms') == value
    assert envelope('--project', '.', *inspect, cwd=project) == value
    assert envelope(*inspect, cwd=project) == value
    assert envelope('--project', str(project), *inspect) == value
    usages = envelope('--project', str(project), 'usages', 'rooms', 'witness-room')
    assert usages['collection'] == 'rooms' and usages['id'] == 'witness-room'
    assert isinstance(usages['usages'], list)
    audit = envelope('--project', str(project), 'asset', 'audit')
    assert audit['projectRoot'] == str(project)
    for args, expected in [
        (['entity', 'rename', 'rooms', 'one'], 'Usage: noveltea entity rename'),
        (['localization', 'view'], 'Usage: noveltea localization view'),
        (['asset', 'import'], 'Usage: noveltea asset import'),
        (['project', 'create'], 'Project directory is required.'),
        (['fmt', '--wat'], 'Usage: noveltea fmt'),
    ]:
        failure = envelope(*args, code=2)
        assert failure['diagnostics'][0]['message'].startswith(expected)

    proven = envelope('--project', str(project), *inspect, '--provenance')
    assert proven['provenance']['label'] == 'explicit'
    assert proven['provenance']['data']['features'] == 'default'
    assert proven['provenance']['data']['stages'][0]['inline']['id'] == 'explicit'
    human = run('--project', str(project), *inspect)
    assert human.returncode == 0 and json.loads(human.stdout) == value['record']
    missing = envelope('--project', str(root), *inspect, code=3)
    assert missing['diagnostics'][0]['code'] == 'WORKSPACE_NOT_FOUND'
    absent = envelope('--project', str(project), 'entity', 'inspect', 'rooms', 'absent-room', code=4)
    assert absent['diagnostics'][0]['code'] == 'authoring.entity.not_found'
    damaged = root / 'project with spaces'
    shutil.copytree(project, damaged, ignore=shutil.ignore_patterns('.noveltea'))
    selected = ['--project', str(damaged), *inspect]
    assert envelope(*selected)['record'] == value['record']
    record = damaged / 'records/rooms/witness-room.yaml'
    original = record.read_bytes()
    record.write_text('id: [broken\n')
    malformed = envelope(*selected, code=3)
    assert any(item['code'] == 'WORKSPACE_SOURCE_READ' for item in malformed['diagnostics'])
    assert record.read_text() == 'id: [broken\n'
    # A generic YAML/JSON Schema reader accepts a plain y key, but the
    # restricted source profile requires it to be quoted. Keep the parser
    # reason visible across public validation and both scoped read paths.
    record.write_text('id: witness-room\ndata:\n  bounds:\n    y: 1\n')
    reason = 'Quote numeric or ambiguous YAML mapping keys.'
    path = '/records/rooms/witness-room.yaml'
    for args in [selected, ['--project', str(damaged), 'fmt', '--check']]:
        rejected = envelope(*args, code=3)
        assert any(d['code'] == 'WORKSPACE_SOURCE_READ' and d['path'] == path
                   and reason in d['message'] for d in rejected['diagnostics']), rejected
    rejected = envelope('--project', str(damaged), 'validate', code=3)
    assert any(d['code'] == 'WORKSPACE_SOURCE_READ' and d['path'] == path
               and reason in d['message'] and d['line'] == 4 and d['column'] == 5
               for d in rejected['diagnostics']), rejected
    record.write_bytes(original)
    assert envelope(*selected)['record'] == value['record']
    manifest = damaged / 'project.yaml'
    manifest.write_text(manifest.read_text().replace('schemaVersion: 1', 'schemaVersion: 999'))
    unsupported = envelope(*selected, code=3)
    assert any(item['code'] == 'WORKSPACE_VERSION_UNSUPPORTED' for item in unsupported['diagnostics'])
    assert envelope(*inspect, code=3, cwd=damaged / 'records')['projectRoot'] == str(damaged)

    # Relocated binary owns actual source writes, not just argument routing.
    missing_entrypoint = envelope('--project', str(created), 'validate', code=4)
    assert any(d['code'] == 'COMPILER_ENTRYPOINT_REQUIRED'
               for d in missing_entrypoint['diagnostics'])
    assert envelope('--project', str(created), 'fmt', '--check')['changed'] == 0
    assert envelope('--project', str(created), 'asset', 'audit')['untrackedFiles'] == []
    assert envelope('--project', str(created), 'localization', 'sync', '--dry-run')['dryRun']
    # The generated Project has only a source locale; view needs a target locale.
    view_failure = envelope('--project', str(created), 'localization', 'view', 'en', code=3)
    assert view_failure['diagnostics'][0]['code'] == 'WORKSPACE_SOURCE_READ'
    plan = envelope('--project', str(created), 'entity', 'create', 'rooms',
                    'first-room', '--dry-run')
    assert plan['dryRun'] and plan['plan']['writes']
    entity_file = created / 'records/rooms/first-room.yaml'
    assert not entity_file.exists()
    assert envelope('--project', str(created), 'entity', 'create', 'rooms',
                    'first-room')['plan'] == plan['plan']
    assert entity_file.is_file()
    rename = envelope('--project', str(created), 'entity', 'rename', 'rooms',
                      'first-room', 'second-room', '--dry-run')
    assert rename['fromId'] == 'first-room' and rename['dryRun']
    assert entity_file.is_file()
    envelope('--project', str(created), 'entity', 'rename', 'rooms', 'first-room', 'second-room')
    assert not entity_file.exists()
    renamed = created / 'records/rooms/second-room.yaml'
    assert renamed.is_file()
    envelope('--project', str(created), 'entity', 'delete', 'rooms', 'second-room', '--dry-run')
    assert renamed.is_file()
    envelope('--project', str(created), 'entity', 'delete', 'rooms', 'second-room')
    assert not renamed.exists()
    source_image = source / 'tests/projects/feature-lab/assets/images/ui-pattern.png'
    planned_asset = envelope('--project', str(created), 'asset', 'import',
                             str(source_image), '--dry-run')
    assert planned_asset['dryRun'] and not planned_asset['assets'][0]['alreadyImported']
    asset_file = created / planned_asset['assets'][0]['projectRelativePath']
    assert not asset_file.exists()
    committed_asset = envelope('--project', str(created), 'asset', 'import', str(source_image))
    assert committed_asset['assets'][0]['assetId'] == planned_asset['assets'][0]['assetId']
    assert asset_file.is_file()
    # An already registered in-Project source is recognized without writing;
    # re-importing an external original is intentionally a distinct import.
    repeated_asset = envelope('--project', str(created), 'asset', 'import',
                              str(asset_file), '--dry-run')
    assert repeated_asset['assets'][0]['alreadyImported']
    archive = root / 'portable.ntproject'
    bundle = envelope('--project', str(created), 'project', 'export', '--output', str(archive))
    # Native filesystem paths are serialized with forward slashes even on
    # Windows, where pathlib renders the same path with backslashes.
    assert Path(bundle['outputPath']) == archive, bundle
    assert archive.is_file(), f'Portable Project bundle was not written: {archive}'
    imported = envelope('project', 'import', str(archive), str(root / 'imported'))
    assert Path(imported['projectFilePath']).is_file()
    assert Path(imported['projectFilePath']).read_bytes() == (created / 'project.yaml').read_bytes()
    assert not (Path(imported['projectFilePath']).parent / 'typography.yaml').exists()

    # Optional fixed-root authority: a previous absent-file proof must not
    # hide a newly created Typography from a portable Project bundle.
    typography = created / 'typography.yaml'
    typography.write_text('defaultStyle: body\nstyles:\n  body:\n    fontFamily: sys\n    size: 28\n')
    typography_archive = root / 'typography.ntproject'
    envelope('--project', str(created), 'project', 'export', '--output',
             str(typography_archive))
    imported_typography = root / 'imported-typography'
    envelope('project', 'import', str(typography_archive), str(imported_typography))
    assert (imported_typography / 'typography.yaml').read_bytes() == typography.read_bytes()
    typography.unlink()
    removed_archive = root / 'removed-typography.ntproject'
    envelope('--project', str(created), 'project', 'export', '--output',
             str(removed_archive))
    removed_typography = root / 'imported-removed-typography'
    envelope('project', 'import', str(removed_archive), str(removed_typography))
    assert not (removed_typography / 'typography.yaml').exists()
    print('Native CLI physical mutation, lifecycle and validation contracts passed.')

    # Native-only public authoring seam for #529: no Story catalog or runtime
    # required. Links must survive sparse YAML admission, fmt and portable
    # export/import, including stable nested Scene Event / Dialogue block IDs.
    story_link_project = root / 'narrative-links'
    envelope('project', 'create', str(story_link_project), '--name', 'Narrative Links')
    linked = {}
    for family in ('scenes', 'dialogues', 'interactions', 'rooms'):
        record_id = 'story-' + family
        envelope('--project', str(story_link_project), 'entity', 'create', family, record_id)
        path = story_link_project / 'records' / family / (record_id + '.yaml')
        original = path.read_text()
        updated = 'narrativeRefs: [event.trial, milestone.permission-granted]\n' + original
        nested = family in ('scenes', 'dialogues')
        if nested:
            updated, count = re.subn(r'(?m)^(    - id: [^\n]+\n)',
                                     r'\1      narrativeRefs: [event.trial]\n',
                                     updated, count=1)
            assert count == 1, (family, original)
        path.write_text(updated)
        inspected = envelope('--project', str(story_link_project),
                             'entity', 'inspect', family, record_id)['record']
        assert inspected['narrativeRefs'] == ['event.trial', 'milestone.permission-granted']
        if nested:
            key = 'events' if family == 'scenes' else 'blocks'
            assert inspected['data'][key][0]['narrativeRefs'] == ['event.trial']
            assert inspected['data'][key][0]['id']
        linked[family] = (record_id, inspected, path)
        # A malformed authoring-only locator is an admission error, not
        # silently accepted schema-free metadata or a runtime obligation.
        path.write_text(updated.replace(
            'narrativeRefs: [event.trial, milestone.permission-granted]',
            'narrativeRefs: scene.not-a-story-kind', 1))
        rejected = envelope('--project', str(story_link_project),
                            'entity', 'inspect', family, record_id, code=3)
        assert any(d['code'] == 'WORKSPACE_SOURCE_READ'
                   for d in rejected['diagnostics']), rejected
        path.write_text(updated)
    # Exercise Windows-style tracked YAML on every CI platform. The native
    # formatter may normalize line endings but must not change comment text.
    for _, _, path in linked.values():
        path.write_bytes(path.read_text().replace('\n', '\r\n').encode('utf-8'))
    envelope('--project', str(story_link_project), 'fmt', '--strip-defaults')
    for family, (record_id, inspected, _) in linked.items():
        reopened = envelope('--project', str(story_link_project),
                            'entity', 'inspect', family, record_id)['record']
        assert reopened == inspected, (family, reopened, inspected)
    story_archive = root / 'narrative-links.ntproject'
    envelope('--project', str(story_link_project), 'project', 'export',
             '--output', str(story_archive))
    story_import = root / 'narrative-links-imported'
    envelope('project', 'import', str(story_archive), str(story_import))
    for family, (record_id, inspected, _) in linked.items():
        imported = envelope('--project', str(story_import),
                            'entity', 'inspect', family, record_id)['record']
        assert imported == inspected, (family, imported, inspected)
    print('Native narrative references: schema rejection, nested identity, fmt, export/import passed.')

    # Compare real native runtime packages, not just TypeScript compiler output.
    # Distinct project source paths must never leak Story locators into gameplay.
    with (story_link_project / 'project.yaml').open('a', encoding='utf-8') as manifest:
        manifest.write('\nentrypoint:\n  kind: room\n  id: story-rooms\n')
    unlinked = root / 'narrative-unlinked'
    shutil.copytree(story_link_project, unlinked,
                    ignore=shutil.ignore_patterns('.noveltea'))
    for source_path in (unlinked / 'records').rglob('*.yaml'):
        value = source_path.read_text()
        value = re.sub(r'(?m)^\s*narrativeRefs: \[[^\n]*\]\n', '', value)
        source_path.write_text(value)
    linked_package = root / 'linked-game.ntpkg'
    unlinked_package = root / 'unlinked-game.ntpkg'
    if compiler_identity:
        for project_root, output in [(story_link_project, linked_package),
                                     (unlinked, unlinked_package)]:
            exported = envelope('--project', str(project_root), 'package', 'export',
                                '--output', str(output), timeout=180)
            assert exported['success'] and output.is_file()
        with zipfile.ZipFile(linked_package) as package:
            assert 'required_features' not in json.loads(package.read('manifest.json'))
        assert linked_package.read_bytes() == unlinked_package.read_bytes(), (
            'Author-only narrativeRefs changed the native compiled runtime package.')
        print('Native compiled Runtime Package bytes unchanged by narrative-only references.')
    else:
        # A dirty or unsealed development build may not claim runtime compiler
        # identity; it must reject both projects instead of bypassing the gate.
        for project_root, output in [(story_link_project, linked_package),
                                     (unlinked, unlinked_package)]:
            blocked = envelope('--project', str(project_root), 'package', 'export',
                               '--output', str(output), code=70)
            assert blocked['diagnostics'][0]['code'] == 'CLI_NATIVE_RUNTIME_COMPILER_UNBOUND'
            assert not output.exists()
        print('Unbound native compiler correctly rejects both runtime package exports.')

    # A World Stage is valid authoring even when this CLI has no player renderer.
    spatial = root / 'authored-spatial'
    envelope('project', 'create', str(spatial), '--name', 'Spatial Stage')
    envelope('--project', str(spatial), 'entity', 'create', 'rooms', 'hall')
    with (spatial / 'project.yaml').open('a', encoding='utf-8') as manifest:
        manifest.write('\nentrypoint:\n  kind: room\n  id: hall\n')
    room = spatial / 'records/rooms/hall.yaml'
    room.write_text('id: hall\nlabel: Hall\ndata:\n  displayName: Hall\n  stages:\n    - slotId: world\n      stage: hall-world\n', encoding='utf-8')
    stages = spatial / 'records/stages'
    compositions = spatial / 'records/compositions'
    stages.mkdir(exist_ok=True)
    compositions.mkdir(exist_ok=True)
    (stages / 'hall-world.yaml').write_text(
        'id: hall-world\nlabel: Hall World\ndata:\n  space: world-3d\n  nodes:\n'
        '    - id: camera\n      transform: {position: [0, 0, 4]}\n'
        '      camera: {projection: perspective-3d}\n'
        '    - id: prop\n      composition: outer\n')
    (stages / 'hud.yaml').write_text(
        'id: hud\nlabel: Foreground\ndata:\n  space: canvas-2d\n  nodes:\n'
        '    - id: camera\n      camera: {projection: canvas-2d}\n'
        '    - id: group\n      flatten: true\n      gridMesh: {columns: 2, rows: 3}\n')
    with room.open('a', encoding='utf-8') as mounts:
        mounts.write('    - slotId: foreground\n      stage: hud\n')
    (compositions / 'outer.yaml').write_text(
        'id: outer\nlabel: Outer\ndata:\n  nodes:\n    - id: inner\n      composition: inner\n')
    inner = compositions / 'inner.yaml'
    lab = source / 'tests/projects/feature-lab'
    relative_asset = Path('assets/images/stress-image-1.png')
    (spatial / relative_asset).parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(lab / relative_asset, spatial / relative_asset)
    (spatial / 'records/assets').mkdir(exist_ok=True)
    shutil.copy2(lab / 'records/assets/stress-image-1.yaml', spatial / 'records/assets')
    box = ('id: inner\nlabel: Inner\ndata:\n  nodes:\n    - id: box\n'
           '      mesh: {primitive: box, texture: stress-image-1}\n')
    inner.write_text(box)
    envelope('--project', str(spatial), 'fmt')
    envelope('--project', str(spatial), 'validate')
    # Phase 2 contracts must preserve Phase 1 save hashes when empty, and
    # compile typed defaults, local bindings and sparse overrides natively.
    original_inner = inner.read_text()
    outer_path = compositions / 'outer.yaml'
    original_outer = outer_path.read_text()
    # Keep the resource declarations identical across the three exports, so
    # the only save-contract change is the Composition contract itself.
    extra_records = {
        'animations/contract-animation.yaml': (
            'id: contract-animation\nlabel: Contract Animation\ndata:\n'
            '  canvas: {width: 64, height: 64}\n  defaultMotionId: idle\n'
            '  motions:\n    - id: idle\n      kind: sprite-sequence\n'
            '      frames: [{image: stress-image-1, durationMs: 100}]\n      markers: []\n'),
        'materials/contract-material.yaml': (
            'id: contract-material\nlabel: Contract Material\ndata:\n'
            '  base: {kind: preset, preset: engine-2d}\n'
            '  displayName: Contract Material\n  parameters: {}\n  textures: {}\n'),
        'motion-tracks/contract-track.yaml': (
            'id: contract-track\nlabel: Contract Track\ndata:\n'
            '  durationMs: 1000\n  loop: once\n'
            '  root: {type: oscillate, durationMs: 1000, target: self, kind: vertical, '
            'amplitude: 4, periodMs: 1000}\n'),
    }
    for relative, contents in extra_records.items():
        record = spatial / 'records' / relative
        record.parent.mkdir(exist_ok=True)
        record.write_text(contents)
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        phase_one_package = root / 'phase-one-composition.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output',
                 str(phase_one_package), timeout=180)
    inner.write_text(box.replace('  nodes:', '  inputs: {}\n  signals: {}\n  nodes:'))
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        empty_package = root / 'empty-composition-contract.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output',
                 str(empty_package), timeout=180)
    inner.write_text(box.replace(
        '  nodes:',
        '  inputs:\n    shown: {type: boolean, default: true}\n'
        '    title: {type: string, default: hello}\n'
        '    count: {type: integer, default: 7}\n'
        '    rate: {type: number, default: 1.25}\n'
        '    mode: {type: enum, values: [day, night], default: day}\n'
        '    tint: {type: color, default: "#10203080"}\n'
        '    offset: {type: vec2, default: [2, 3], label: Offset, group: Transform, '
        'min: -10, max: 10, step: 0.5, viewportHandle: true}\n'
        '    pivot: {type: vec3, default: [1, 2, 3]}\n'
        '    image:\n      type: asset\n      allowedKinds: [image]\n'
        '      default: {$ref: {collection: assets, id: stress-image-1}}\n'
        '    animation: {type: animation, default: {$ref: {collection: animations, id: contract-animation}}}\n'
        '    material: {type: material, default: {$ref: {collection: materials, id: contract-material}}}\n'
        '    track: {type: motion-track, default: {$ref: {collection: motion-tracks, id: contract-track}}}\n'
        '  signals: {selected: {shown: {type: boolean}}}\n  nodes:'
    ).replace('      mesh:',
              '      bindings: {visible: shown, transform.position: offset, transform.pivot: pivot}\n'
              '      inputRegion:\n        shape: rect\n'
              '        rect: {x: 0, "y": 0, width: 1, height: 1}\n'
              '        signal:\n          name: selected\n'
              '          payload:\n            shown: {input: shown}\n      mesh:'))
    outer_path.write_text(
        'id: outer\nlabel: Outer\ndata:\n  nodes:\n    - id: inner\n'
        '      composition: inner\n      inputs: {shown: false}\n')
    envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        typed_package = root / 'typed-composition-contract.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output',
                 str(typed_package), timeout=180)
        with (zipfile.ZipFile(phase_one_package) as phase_one,
              zipfile.ZipFile(empty_package) as empty, zipfile.ZipFile(typed_package) as typed):
            empty_game = json.loads(empty.read('game'))
            typed_game = json.loads(typed.read('game'))
            assert json.loads(phase_one.read('game'))['saveContract'] == empty_game['saveContract']
            assert empty_game['saveContract'] != typed_game['saveContract']
            assert 'inputs' not in next(c for c in empty_game['compositions'] if c['id'] == 'inner')
            inputs = next(c for c in typed_game['compositions'] if c['id'] == 'inner')['inputs']
            assert inputs['shown']['default'] is True
            assert inputs['title']['default'] == 'hello'
            assert inputs['image']['default'] == {'kind': 'asset', 'id': 'stress-image-1'}
            for name, kind, value in [
                ('count', 'integer', 7), ('rate', 'number', 1.25),
                ('mode', 'enum', 'day'), ('tint', 'color', '#10203080'),
                ('offset', 'vec2', [2, 3]), ('pivot', 'vec3', [1, 2, 3]),
                ('animation', 'animation', {'kind': 'animation', 'id': 'contract-animation'}),
                ('material', 'material', {'kind': 'material', 'id': 'contract-material'}),
                ('track', 'motion-track', {'kind': 'motion-track', 'id': 'contract-track'}),
            ]:
                assert inputs[name]['type'] == kind and inputs[name]['default'] == value, inputs[name]
    outer_path.write_text(outer_path.read_text().replace('shown: false', 'private: false'))
    failed = envelope('--project', str(spatial), 'validate', code=4)
    assert any('/inputs/private' in diagnostic.get('path', '')
               for diagnostic in failed['diagnostics']), failed
    inner.write_text(original_inner)
    outer_path.write_text(original_outer)
    for relative in extra_records:
        (spatial / 'records' / relative).unlink()
    motion_dir = spatial / 'records/motion-tracks'
    motion_dir.mkdir(exist_ok=True)
    preset = motion_dir / 'bob.yaml'
    preset_text = (
        'id: bob\nlabel: Bob\ndata:\n  durationMs: 1000\n  loop: ping-pong\n'
        '  blend: additive\n  markers:\n'
        '    - {timeMs: 500, name: integer, payload: -7}\n'
        '    - {timeMs: 750, name: fraction, payload: 1.25}\n'
        '  root:\n    type: oscillate\n    durationMs: 1000\n'
        '    target: self\n    kind: vertical\n    amplitude: 4\n    periodMs: 1000\n')
    hud_file = stages / 'hud.yaml'
    baseline_hud = hud_file.read_text()
    baseline_inner = inner.read_text()
    if compiler_identity:
        before = root / 'before-motion.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output', str(before), timeout=180)
        with zipfile.ZipFile(before) as package:
            baseline_hash = json.loads(package.read('game'))['saveContract']
    preset.write_text(preset_text)
    inline = (
        '  motionTracks:\n    - id: move\n      durationMs: 100\n      root:\n'
        '        type: keyframes\n        durationMs: 100\n        target: [TARGET]\n'
        '        property: position\n        frames:\n'
        '          - {timeMs: 0, value: [0, 0, 0]}\n'
        '          - {timeMs: 100, value: [1, 2, 0], easing: {x1: 0.25, y1: 0.1, x2: 0.25, y2: 1}}\n'
        '    - id: reset\n      durationMs: 200\n      root:\n'
        '        type: sequence\n        durationMs: 200\n        children:\n'
        '          - type: keyframes\n            durationMs: 100\n'
        '            target: [TARGET]\n            property: position\n            frames:\n'
        '              - {timeMs: 0, value: [1, 2, 0]}\n'
        '              - {timeMs: 100, value: [0, 2, 0]}\n'
        '          - type: keyframes\n            durationMs: 100\n'
        '            target: [TARGET]\n            property: position\n            frames:\n'
        '              - {timeMs: 0, value: [0, 2, 0]}\n'
        '              - {timeMs: 100, value: [0, 0, 0]}\n')
    hud_file.write_text(baseline_hud + inline.replace('TARGET', 'group'))
    inner.write_text(baseline_inner + inline.replace('TARGET', 'box'))
    envelope('--project', str(spatial), 'fmt')
    envelope('--project', str(spatial), 'validate')
    formatted_motion = [path.read_bytes() for path in (preset, hud_file, inner)]
    envelope('--project', str(spatial), 'fmt')
    assert formatted_motion == [path.read_bytes() for path in (preset, hud_file, inner)]
    if compiler_identity:
        with_motion = root / 'with-motion.ntpkg'
        envelope('--project', str(spatial), 'package', 'export',
                 '--output', str(with_motion), timeout=180)
        with zipfile.ZipFile(with_motion) as package:
            game = json.loads(package.read('game'))
            assert game['motionTracks'][0]['id'] == 'bob'
            markers = game['motionTracks'][0]['markers']
            assert type(markers[0]['payload']) is int and markers[0]['payload'] == -7
            assert type(markers[1]['payload']) is float and markers[1]['payload'] == 1.25
            assert [t['id'] for t in next(s for s in game['stages'] if s['id'] == 'hud')['motionTracks']] == ['move', 'reset']
            assert [t['id'] for t in next(s for s in game['compositions'] if s['id'] == 'inner')['motionTracks']] == ['move', 'reset']
            assert game['saveContract'] != baseline_hash
    preset.write_text(preset_text.replace('periodMs: 1000', 'periodMs: 0'))
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert rejected['diagnostics'], rejected
    # A schema-valid but domain-invalid scale track must identify its owning record.
    preset.write_text(preset_text.replace('kind: vertical', 'kind: scale'))
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert any(d['path'].startswith('/motion-tracks/bob/data')
               for d in rejected['diagnostics']), rejected
    preset.unlink()
    hud_file.write_text(baseline_hud)
    inner.write_text(baseline_inner)

    # End-to-end packaged witness (#679): a standalone records/motion-tracks/
    # record referenced exclusively by a Scene `stage-motion` cue must be
    # preserved in FeatureContractGraph roots and survive package export, while
    # a missing track ref fails validation.
    scene_only_track = motion_dir / 'scene-only.yaml'
    scene_only_track.write_text(
        'id: scene-only\nlabel: Scene Only Cue\ndata:\n  durationMs: 250\n  loop: once\n'
        '  blend: replace\n  markers:\n'
        '    - {timeMs: 125, name: halfway, signal: cue.reached}\n'
        '  root:\n    type: keyframes\n    durationMs: 250\n    target: self\n'
        '    property: position\n    frames:\n'
        '      - {timeMs: 0, value: [0, 0, 0]}\n'
        '      - {timeMs: 250, value: [16, 0, 0]}\n')
    scenes_dir = spatial / 'records/scenes'
    scenes_dir.mkdir(exist_ok=True)
    motion_scene = scenes_dir / 'motion-cue.yaml'
    motion_scene_text = (
        'id: motion-cue\nlabel: Motion Cue\ndata:\n  displayName: Motion Cue\n'
        '  stage:\n    kind: inherited\n  events:\n'
        '    - id: cue\n      label: Cue\n      enabled: true\n'
        '      timeline: {trackId: main, startMs: 0, durationMs: 0}\n'
        '      completionDependencies: []\n'
        '      type: stage-motion\n      owner: active-room\n'
        '      target:\n        slotId: foreground\n        address:\n'
        '          compositionInstances: []\n          terminal: [group]\n'
        '      mode: once\n'
        '      track:\n        kind: record\n        track: scene-only\n'
        '      persistence: commit\n      await: true\n      skippable: true\n'
        '      clock: gameplay\n      playbackRate: 1\n'
        '  terminal:\n    kind: return\n    outcome: null\n')
    motion_scene.write_text(motion_scene_text)
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        scene_only_pkg = root / 'scene-only-motion.ntpkg'
        envelope('--project', str(spatial), 'package', 'export',
                 '--output', str(scene_only_pkg), timeout=180)
        with zipfile.ZipFile(scene_only_pkg) as package:
            game = json.loads(package.read('game'))
            assert [t['id'] for t in game['motionTracks']] == ['scene-only']
            assert game['motionTracks'][0]['markers'][0]['signal'] == 'cue.reached'
            compiled_scene = next(s for s in game['definitions']['scenes'] if s['id'] == 'motion-cue')
            stage_motion_inst = next(
                e['instruction'] for e in compiled_scene['program']['events'] if e['id'] == 'cue')
            assert stage_motion_inst['kind'] == 'stage-motion'
            assert stage_motion_inst['mode'] == 'once'
            assert stage_motion_inst['persistence'] == 'commit'
            assert stage_motion_inst['track'] == {'kind': 'record', 'id': 'scene-only'}
    motion_scene.write_text(motion_scene_text.replace('track: scene-only', 'track: missing-track'))
    missing_motion = envelope('--project', str(spatial), 'validate', code=4)
    assert missing_motion['diagnostics'], missing_motion
    motion_scene.unlink()
    scene_only_track.unlink()

    # #683: a World-stage Composition's resource operand is referenced only
    # by the Scene cue, not by a mount, default, or visual declaration.
    scene_asset = Path('assets/images/stress-image-2.png')
    shutil.copy2(lab / scene_asset, spatial / scene_asset)
    scene_asset_record = spatial / 'records/assets/stress-image-2.yaml'
    shutil.copy2(lab / 'records/assets/stress-image-2.yaml', scene_asset_record)
    outer_path.write_text(original_outer.replace(
        '  nodes:',
        '  inputs:\n    portrait:\n      type: asset\n      allowedKinds: [image]\n'
        '      default: {$ref: {collection: assets, id: stress-image-1}}\n'
        '  signals: {selected: {}}\n  nodes:'
    ) + '    - id: portrait\n      visual: {kind: image, image: stress-image-1}\n'
        '      bindings: {visual.source: portrait}\n'
        '      inputRegion:\n        shape: rect\n'
        '        rect: {x: 0, "y": 0, width: 1, height: 1}\n'
        '        signal: {name: selected, payload: {}}\n')
    composition_scene = scenes_dir / 'composition-cue.yaml'
    composition_scene_text = (
        'id: composition-cue\nlabel: Composition Cue\ndata:\n  displayName: Composition Cue\n'
        '  stage:\n    kind: inherited\n  events:\n'
        '    - id: cue\n      label: Cue\n      enabled: true\n'
        '      timeline: {trackId: main, startMs: 0, durationMs: 0}\n'
        '      completionDependencies: []\n'
        '      type: set-composition-inputs\n      owner: active-room\n'
        '      target:\n        slotId: world\n        address:\n'
        '          compositionInstances: []\n          terminal: [prop]\n'
        '      set:\n        portrait: {$ref: {collection: assets, id: stress-image-2}}\n'
        '      clear: []\n      resetAll: false\n'
        '    - id: wait\n      label: Wait\n      enabled: true\n'
        '      timeline: {trackId: main, startMs: 0, durationMs: 0}\n'
        '      completionDependencies: []\n'
        '      type: wait\n      waitKind: composition-signal\n      owner: active-room\n'
        '      target:\n        kind: instance\n        slotId: world\n        address:\n'
        '          compositionInstances: []\n          terminal: [prop]\n'
        '      signalId: selected\n      skippable: true\n'
        '  terminal:\n    kind: return\n    outcome: null\n')
    if compiler_identity:
        without_cue = root / 'without-composition-cue.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output',
                 str(without_cue), timeout=180)
        with zipfile.ZipFile(without_cue) as package:
            assert scene_asset.as_posix() not in package.namelist()
    composition_scene.write_text(composition_scene_text)
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        with_cue = root / 'with-composition-cue.ntpkg'
        envelope('--project', str(spatial), 'package', 'export', '--output',
                 str(with_cue), timeout=180)
        with zipfile.ZipFile(with_cue) as package:
            assert scene_asset.as_posix() in package.namelist()
            assert 'spatial-3d' in json.loads(package.read('manifest.json'))['required_features']
            game = json.loads(package.read('game'))
            compiled_scene = next(s for s in game['definitions']['scenes']
                                  if s['id'] == 'composition-cue')
            cue, wait = [event['instruction'] for event in compiled_scene['program']['events']]
            assert cue['kind'] == 'set-composition-inputs'
            assert cue['set'] == {'portrait': {'kind': 'asset', 'id': 'stress-image-2'}}
            assert {name: cue[name] for name in ('durationMs', 'easing', 'clock', 'skippable', 'await')} == {
                'durationMs': 0, 'easing': 'linear', 'clock': 'gameplay', 'skippable': True, 'await': False}
            assert wait['kind'] == 'wait-composition-signal'
            assert wait['target']['address']['terminal'] == ['prop']
            assert game['saveContract'].startswith('sc2:')
    composition_scene.write_text(composition_scene_text.replace('id: stress-image-2', 'id: missing'))
    assert envelope('--project', str(spatial), 'validate', code=4)['diagnostics']
    transform_scene = (
        'id: composition-cue\nlabel: Composition Cue\ndata:\n  displayName: Composition Cue\n'
        '  stage:\n    kind: inherited\n  events:\n'
        '    - id: move\n      type: set-stage-transform\n      owner: active-room\n'
        '      target: {slotId: world, address: {compositionInstances: [], terminal: [prop]}}\n'
        '      set: {position: [1, 2, 3]}\n'
        '  terminal:\n    kind: return\n    outcome: null\n')
    composition_scene.write_text(transform_scene)
    envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    # Defaults stay out of the canonical file.
    formatted = composition_scene.read_text()
    for name in ('resetAll', 'clear', 'durationMs', 'easing', 'clock', 'skippable', 'await'):
        assert name not in formatted, formatted
    composition_scene.write_text(
        transform_scene.replace('position: [1, 2, 3]', 'lookAt: {worldPoint: [1, 2, 3]}'))
    envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    assert 'up:' not in composition_scene.read_text(), composition_scene.read_text()
    for old, new in [
        ('set: {position: [1, 2, 3]}', 'set: {}'),
        ('set: {position: [1, 2, 3]}', 'set: {position: [1, 2, 3]}\n      clear: [position]'),
        ('set: {position: [1, 2, 3]}', 'set: {}\n      clear: [scale, scale]'),
        ('[1, 2, 3]', '[1, 2]'),
        ('terminal: [prop]', 'terminal: [missing]'),
        ('position: [1, 2, 3]', 'lookAt: {}'),
        ('position: [1, 2, 3]', 'lookAt: {worldPoint: [1, 2, 3], offset: [0, 1, 0]}'),
        ('position: [1, 2, 3]', 'lookAt: {worldPoint: [1, 2, 3], up: [0, 0, 0]}'),
        ('position: [1, 2, 3]', 'rotationDeg: [0, 0, 0], lookAt: {worldPoint: [1, 2, 3]}'),
        ('compositionInstances: []', 'compositionInstances: [[prop]]'),
    ]:
        assert old in transform_scene
        composition_scene.write_text(transform_scene.replace(old, new))
        assert envelope('--project', str(spatial), 'validate', code=4)['diagnostics'], new
    lens_scene = (
        'id: composition-cue\nlabel: Composition Cue\ndata:\n  displayName: Composition Cue\n'
        '  stage:\n    kind: inherited\n  events:\n'
        '    - id: zoom\n      type: set-camera-lens\n      owner: active-room\n'
        '      target: {slotId: world, address: {compositionInstances: [], terminal: [camera]}}\n'
        '      set: {fovDeg: 35}\n'
        '  terminal:\n    kind: return\n    outcome: null\n')
    dolly_scene = lens_scene.replace('type: set-camera-lens', 'type: set-stage-transform').replace(
        'set: {fovDeg: 35}', 'set: {position: [1, 2, 3], lens: {fovDeg: 35}}')
    for scene in (lens_scene.replace('set: {fovDeg: 35}', 'clear: true'), dolly_scene, lens_scene):
        composition_scene.write_text(scene)
        envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    for name in ('clear', 'durationMs', 'easing', 'clock', 'skippable', 'await'):
        assert name not in composition_scene.read_text(), composition_scene.read_text()
    for scene, old, new in [
        (lens_scene, 'fovDeg: 35', 'zoom: 2'),
        (lens_scene, 'fovDeg: 35', 'fovDeg: 180'),
        (lens_scene, 'fovDeg: 35', 'fovDeg: 35, zoom: 2'),
        (lens_scene, 'set: {fovDeg: 35}', 'set: {}'),
        (lens_scene, 'set: {fovDeg: 35}', 'set: {fovDeg: 35}\n      clear: true'),
        (lens_scene, '      set: {fovDeg: 35}\n', ''),
        (lens_scene, 'terminal: [camera]', 'terminal: [prop]'),
        (dolly_scene, 'fovDeg: 35', 'verticalSize: 2'),
        (dolly_scene, 'lens: {fovDeg: 35}}', 'lens: {fovDeg: 35}}\n      clear: [lens]'),
    ]:
        assert old in scene
        composition_scene.write_text(scene.replace(old, new))
        assert envelope('--project', str(spatial), 'validate', code=4)['diagnostics'], new
    camera_scene = (
        'id: composition-cue\nlabel: Composition Cue\ndata:\n  displayName: Composition Cue\n'
        '  stage:\n    kind: inherited\n  events:\n'
        '    - id: cut\n      type: set-stage-camera\n      owner: active-room\n'
        '      target: {slotId: world}\n'
        '      camera: {compositionInstances: [], terminal: [camera]}\n'
        '  terminal:\n    kind: return\n    outcome: null\n')
    composition_scene.write_text(camera_scene)
    envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    for name in ('selectionOwner', 'output', 'clear', 'durationMs', 'easing', 'await'):
        assert name not in composition_scene.read_text(), composition_scene.read_text()
    composition_scene.write_text(camera_scene.replace(
        'camera: {compositionInstances: [], terminal: [camera]}', 'clear: true\n      durationMs: 400\n'
        '      easing: ease-out\n      clock: unscaled\n      skippable: false\n      await: true'))
    envelope('--project', str(spatial), 'validate')
    for old, new in [
        ('terminal: [camera]}', 'terminal: [camera]}\n      clear: true'),
        ('      camera: {compositionInstances: [], terminal: [camera]}\n', ''),
        ('terminal: [camera]', 'terminal: [prop]'),
        ('compositionInstances: []', 'compositionInstances: [[prop]]'),
        ('{slotId: world}', '{slotId: world, output: missing}'),
        ('{slotId: world}', '{slotId: world}\n      selectionOwner: runtime-session'),
        ('{slotId: world}', '{slotId: world}\n      durationMs: -1'),
    ]:
        assert old in camera_scene
        composition_scene.write_text(camera_scene.replace(old, new))
        assert envelope('--project', str(spatial), 'validate', code=4)['diagnostics'], new
    composition_scene.unlink()
    # A Dialogue cue holds the same change at one point of its Line.
    stage_talk = scenes_dir.parent / 'dialogues' / 'stage-talk.yaml'
    stage_talk.parent.mkdir(parents=True, exist_ok=True)
    talk = (
        'id: stage-talk\nlabel: Stage Talk\ndata:\n  entryBlockId: start\n  blocks:\n'
        '    - id: start\n      type: sequence\n      segments:\n'
        '        - id: line\n          type: line\n          text: Look here\n          cues:\n'
        '            - id: cut\n              kind: set-stage-camera\n              owner: active-room\n'
        '              position: {start: 1}\n              target: {slotId: world}\n'
        '              camera: {compositionInstances: [], terminal: [camera]}\n'
        '            - id: dolly\n              kind: set-stage-transform\n              owner: active-room\n'
        '              position: {start: 2}\n'
        '              target: {slotId: world, address: {compositionInstances: [], terminal: [camera]}}\n'
        '              set: {lookAt: {worldPoint: [1, 2, 3]}, lens: {fovDeg: 35}}\n'
        '            - id: zoom\n              kind: set-camera-lens\n              owner: active-room\n'
        '              position: {start: 3}\n'
        '              target: {slotId: world, address: {compositionInstances: [], terminal: [camera]}}\n'
        '              clear: true\n'
        '  completion:\n    kind: end\n')
    stage_talk.write_text(talk)
    envelope('--project', str(spatial), 'validate')
    envelope('--project', str(spatial), 'fmt')
    for name in ('selectionOwner', 'resetAll', 'up:', 'durationMs', 'easing', 'await', 'order'):
        assert name not in stage_talk.read_text(), stage_talk.read_text()
    for old, new in [
        ('position: {start: 1}', 'position: {start: 1, end: 2}'),
        ('terminal: [camera]}\n            - id: dolly', 'terminal: [prop]}\n            - id: dolly'),
        ('fovDeg: 35', 'zoom: 2'),
        ('worldPoint: [1, 2, 3]', 'worldPoint: [1, 2, 3], up: [0, 0, 0]'),
        ('clear: true', 'clear: true\n              set: {fovDeg: 35}'),
    ]:
        assert old in talk
        stage_talk.write_text(talk.replace(old, new))
        errors = [d for d in envelope('--project', str(spatial), 'validate', code=4)['diagnostics']
                  if d['severity'] == 'error']
        assert errors and all('/dialogues/' in d['path'] for d in errors), (new, errors)
    stage_talk.unlink()
    scene_asset_record.unlink()
    (spatial / scene_asset).unlink()
    outer_path.write_text(original_outer)

    drivers = (
        '      reactiveDrivers:\n'
        '        - {type: pointer-parallax, property: position, axisScale: [2, 3, 0], maxOffset: 5, smoothTimeMs: 50}\n'
        '        - {type: spring, property: position, stiffness: 100, dampingRatio: 1, maxDisplacement: 3}\n'
        '        - {type: smooth-damp, property: scale, smoothTimeMs: 100, maxSpeed: 2}\n'
        '        - {type: noise-drift, property: rotationDeg, clock: unscaled, frequencyHz: 2, amplitude: [0, 0, 1]}\n')
    inner.write_text(box + drivers)
    envelope('--project', str(spatial), 'fmt')
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        with_drivers = root / 'with-drivers.ntpkg'
        envelope('--project', str(spatial), 'package', 'export',
                 '--output', str(with_drivers), timeout=180)
        with zipfile.ZipFile(with_drivers) as package:
            game = json.loads(package.read('game'))
            compiled_drivers = next(s for s in game['compositions']
                                    if s['id'] == 'inner')['nodes'][0]['reactiveDrivers']
            assert [d['type'] for d in compiled_drivers] == [
                'pointer-parallax', 'spring', 'smooth-damp', 'noise-drift']
            assert game['saveContract'] != baseline_hash
    for old, new in [
        ('stiffness: 100', 'stiffness: 0'),
        ('dampingRatio: 1', 'dampingRatio: -1'),
        ('smoothTimeMs: 100', 'smoothTimeMs: 0'),
        ('frequencyHz: 2', 'frequencyHz: 0'),
        ('axisScale: [2, 3, 0]', 'axisScale: 2'),
        ('property: position', 'property: sessionState'),
        ('frequencyHz: 2', 'frequencyHz: 2, signal: gameplay'),
        ('amplitude: [0, 0, 1]', 'amplitude: [0, 0, -1]'),
    ]:
        inner.write_text(box + drivers.replace(old, new, 1))
        rejected = envelope('--project', str(spatial), 'validate', code=4)
        assert rejected['diagnostics'], rejected
    inner.write_text(baseline_inner)
    if compiler_identity:
        output = root / 'spatial.ntpkg'
        envelope('--project', str(spatial), 'package', 'export',
                 '--output', str(output), timeout=180)
        with zipfile.ZipFile(output) as package:
            assert json.loads(package.read('manifest.json'))['required_features'] == ['spatial-3d']
            assert relative_asset.as_posix() in package.namelist()
            game = json.loads(package.read('game'))
            assert game['saveContract'].startswith('sc2:')
            assert game['roomStageMounts']['hall'] == [
                {'slotId': 'world', 'stage': {'kind': 'stage', 'id': 'hall-world'}},
                {'slotId': 'foreground', 'stage': {'kind': 'stage', 'id': 'hud'}}]
    # A sibling node: a mesh and a composition cannot share one.
    inner.write_text(box + '    - id: nested\n      composition: outer\n')
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert any('cycle' in d['message'].lower() for d in rejected['diagnostics']), rejected

    # Validate Material applications in their effective Stage space, not just in
    # the Composition record where the application was authored.
    inner.write_text(box)
    materials = spatial / 'records/materials'
    materials.mkdir(exist_ok=True)
    (materials / 'stage-material.yaml').write_text(
        'id: stage-material\nlabel: Stage Material\ndata:\n'
        '  base: {kind: preset, preset: engine-2d}\n'
        '  displayName: Stage Material\n  parameters: {}\n  textures: {}\n')
    application = '{material: stage-material, parameters: {}, textures: {}}'
    visual_node = ('    - id: material-visual\n'
                   '      visual: {kind: image, image: stress-image-1}\n'
                   f'      materialApplication: {application}\n')
    world = stages / 'hall-world.yaml'
    hud = stages / 'hud.yaml'
    world_text, hud_text = world.read_text(), hud.read_text()
    material_composition = compositions / 'material-visual.yaml'
    material_composition.write_text(
        'id: material-visual\nlabel: Material Visual\ndata:\n  nodes:\n' + visual_node)
    hud.write_text(hud_text + '    - id: material-instance\n      composition: material-visual\n')
    envelope('--project', str(spatial), 'validate')
    world.write_text(world_text + visual_node)
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert any('World Visual' in d['message'] for d in rejected['diagnostics']), rejected
    world.write_text(world_text)
    outer = compositions / 'outer.yaml'
    outer_text = outer.read_text()
    outer.write_text(outer_text + '    - id: material-instance\n      composition: material-visual\n')
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert any('World Visual' in d['message'] for d in rejected['diagnostics']), rejected
    outer.write_text(outer_text)
    mesh_node = ('    - id: material-mesh\n      mesh:\n        primitive: box\n'
                 f'        materialApplication: {application}\n')
    world.write_text(world_text + mesh_node)
    envelope('--project', str(spatial), 'validate', code=4)
    world.write_text(world_text)
    unused = compositions / 'material-mesh.yaml'
    unused.write_text('id: material-mesh\nlabel: Material Mesh\ndata:\n  nodes:\n' + mesh_node)
    envelope('--project', str(spatial), 'validate', code=4)
    unused.unlink()
    envelope('--project', str(spatial), 'validate')
    # Numeric Material targets must resolve to a unique occurrence binding, never a
    # renderer-owned uniform or an arbitrary SessionState property.
    shutil.copy2(lab / 'records/materials/engine2d-draw-contract.yaml', materials)
    (spatial / 'shaders').mkdir(exist_ok=True)
    shutil.copy2(lab / 'shaders/engine2d-draw-contract.fs.sc', spatial / 'shaders')
    numeric_visual = (
        '    - id: driven-material\n'
        '      visual: {kind: image, image: stress-image-1}\n'
        '      materialApplication:\n'
        '        material: engine2d-draw-contract\n'
        '        parameters:\n'
        '          u_strength: {type: float, source: {kind: literal, value: 0.25}}\n'
        '      reactiveDrivers:\n'
        '        - {type: pointer-parallax, property: materialParameter, parameter: u_strength, axisScale: 0.25, maxOffset: 1}\n')
    hud.write_text(hud_text + numeric_visual)
    envelope('--project', str(spatial), 'fmt')
    envelope('--project', str(spatial), 'validate')
    implicit_numeric = numeric_visual.replace(
        '        parameters:\n'
        '          u_strength: {type: float, source: {kind: literal, value: 0.25}}\n', '')
    hud.write_text(hud_text + implicit_numeric)
    envelope('--project', str(spatial), 'validate')
    if compiler_identity:
        driven_material = root / 'driven-material.ntpkg'
        envelope('--project', str(spatial), 'package', 'export',
                 '--output', str(driven_material), timeout=180)
        with zipfile.ZipFile(driven_material) as package:
            game = json.loads(package.read('game'))
            node = next(n for s in game['stages'] if s['id'] == 'hud'
                        for n in s['nodes'] if n['id'] == 'driven-material')
            assert node['materialApplication']['parameters'] == [
                {'name': 'u_strength', 'type': 'float',
                 'source': {'kind': 'literal', 'value': {'type': 'float', 'value': 0.25}}}]
    hud.write_text(hud_text + numeric_visual.replace('parameter: u_strength', 'parameter: unknown'))
    rejected = envelope('--project', str(spatial), 'validate', code=4)
    assert any(d['path'].startswith('/stages/hud/data') for d in rejected['diagnostics']), rejected
    hud.write_text(hud_text)
    envelope('--project', str(spatial), 'validate')

    # Font coverage is a public validation contract, not only static YAML admission.
    coverage_root = root / 'font-coverage'
    envelope('project', 'create', str(coverage_root), '--name', 'Native Font Coverage')
    envelope('--project', str(coverage_root), 'entity', 'create', 'rooms', 'sample-room')
    (coverage_root / 'project.yaml').open('a', encoding='utf-8').write(
        '\nentrypoint:\n  kind: room\n  id: sample-room\n')
    message_file = coverage_root / 'i18n/messages.yaml'
    message_file.write_text(message_file.read_text().replace(
        'messages: {}',
        'messages:\n  17111111-1111-4111-8111-111111111111:\n'
        '    kind: named\n    key: coverage.test\n    source: "珍"'))
    with (coverage_root / 'i18n/project.yaml').open('a', encoding='utf-8') as file:
        file.write('  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n')
    uncovered = envelope('--project', str(coverage_root), 'validate', code=6)
    gaps = [d for d in uncovered['diagnostics'] if d['code'] == 'localization.font_coverage']
    assert {d['message'].split("Locale '", 1)[1].split("'", 1)[0] for d in gaps} == {'en', 'fr'}
    assert all(d['path'] ==
               '/localization/messages/17111111-1111-4111-8111-111111111111/source'
               for d in gaps)
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(coverage_root),
             'validate'], cwd=root, env=environment, capture_output=True, text=True, timeout=60)
        assert reference.returncode == 6
        assert uncovered == json.loads(reference.stdout)
    print('Native CLI font coverage validation matches production.')

    # Repeated missing clusters share one finding per Message/locale/stack/cluster,
    # with an exact count and the same source coordinates.
    original_messages = message_file.read_text(encoding='utf-8')
    message_file.write_text(original_messages.replace('source: "珍"',
                                                      'source: "' + '珍' * 256 + '"'),
                            encoding='utf-8')
    repeated = subprocess.run(
        [str(installed), '--no-daemon', '--json', '--project', str(coverage_root), 'validate'],
        cwd=root, env={**environment, 'NOVELTEA_VALIDATION_WORK_PROFILE': '1'},
        capture_output=True, text=True, timeout=60)
    profiled = json.loads(repeated.stdout)
    if repeated.returncode == 70:
        assert profiled['diagnostics'][0]['code'] == 'VALIDATION_PROFILE_UNAVAILABLE', profiled
        profiled = envelope('--project', str(coverage_root), 'validate', code=6)
    else:
        assert repeated.returncode == 6 and not repeated.stderr, repeated
        work = profiled['validationWork']['diagnosticLocations']
        assert work['findings'] <= 3, work
        assert work['uniquePaths'] <= 2, work
        assert work['sources'] <= 2, work
        assert work['sourceReads'] == work['yamlDecodes'] == 0, work
    repeated_gaps = [d for d in profiled['diagnostics']
                     if d['code'] == 'localization.font_coverage']
    assert len(repeated_gaps) == 2, len(repeated_gaps)
    for gap in repeated_gaps:
        locale = gap['message'].split("Locale '", 1)[1].split("'", 1)[0]
        original = next(d for d in gaps if "Locale '" + locale + "'" in d['message'])
        assert gap == {**original, 'message': original['message'].replace(
            ' Message:', ' (256 occurrences). Message:', 1)}, gap
    message_file.write_text(original_messages, encoding='utf-8')

    # Portable-source and entrypoint failures must not suppress font coverage.
    coverage_manifest = coverage_root / 'project.yaml'
    coverage_text = coverage_manifest.read_text()
    missing_portable = with_distribution_notice(coverage_text, 'notes/DOESNOTEXIST.md')
    assert missing_portable != coverage_text
    for manifest_text, has_entrypoint in (
            (missing_portable, True),
            (missing_portable.replace('\nentrypoint:\n  kind: room\n  id: sample-room\n', ''),
             False)):
        coverage_manifest.write_text(manifest_text)
        mixed = envelope('--project', str(coverage_root), 'validate', code=6)
        mixed_codes = {d['code'] for d in mixed['diagnostics']}
        assert {'WORKSPACE_SOURCE_READ', 'authoring.distribution-notice.invalid',
                'localization.font_coverage'} <= mixed_codes, mixed
        assert ('COMPILER_ENTRYPOINT_REQUIRED' not in mixed_codes) == has_entrypoint, mixed
        assert envelope('--no-daemon', '--project', str(coverage_root),
                        'validate', code=6) == mixed
    coverage_manifest.write_text(coverage_text)

    notices = root / 'missing-notice'
    shutil.copytree(created, notices, ignore=shutil.ignore_patterns('.noveltea'))
    manifest = notices / 'project.yaml'
    manifest.write_text(with_distribution_notice(manifest.read_text(), 'notes/DOESNOTEXIST.md'))
    missing_notice = envelope('--project', str(notices), 'validate', code=4)
    assert any(d['code'] == 'authoring.distribution-notice.invalid'
               for d in missing_notice['diagnostics']), missing_notice
    portable = next(d for d in missing_notice['diagnostics']
                    if d['code'] == 'WORKSPACE_SOURCE_READ')
    assert 'Portable Project source is missing: notes/DOESNOTEXIST.md' in (
        portable['message'])
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(notices), 'validate'],
            cwd=root, env=environment, capture_output=True, text=True, timeout=60)
        assert reference.returncode == 4
        assert missing_notice == json.loads(reference.stdout)
    notice_file = notices / 'notes/DOESNOTEXIST.md'
    notice_file.parent.mkdir(parents=True)
    notice_file.write_text('')
    empty_notice = envelope('--project', str(notices), 'validate', code=4)
    assert any(d['code'] == 'authoring.distribution-notice.invalid' and
               'empty, too large, or contains prohibited controls' in d['message']
               for d in empty_notice['diagnostics'])
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(notices), 'validate'],
            cwd=root, env=environment, capture_output=True, text=True, timeout=60)
        assert reference.returncode == 4
        assert empty_notice == json.loads(reference.stdout)
    notice_file.write_bytes(b'Invalid encoding: \xff\xfe')
    invalid_utf8_notice = envelope('--project', str(notices), 'validate', code=4)
    assert any(d['code'] == 'authoring.distribution-notice.invalid' and
               'missing, unsafe, or invalid UTF-8' in d['message']
               for d in invalid_utf8_notice['diagnostics'])
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(notices), 'validate'],
            cwd=root, env=environment, capture_output=True, text=True, timeout=60)
        assert reference.returncode == 4
        assert invalid_utf8_notice == json.loads(reference.stdout)
    notice_file.write_bytes(b'Prohibited control: \x01')
    control_notice = envelope('--project', str(notices), 'validate', code=4)
    assert any(d['code'] == 'authoring.distribution-notice.invalid' and
               'contains prohibited controls' in d['message']
               for d in control_notice['diagnostics'])
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(notices), 'validate'],
            cwd=root, env=environment, capture_output=True, text=True, timeout=60)
        assert reference.returncode == 4
        assert control_notice == json.loads(reference.stdout)

    # The embedded shader compiler can print annotated failed source directly
    # to process stdout. The public relocated native CLI must still emit one
    # strict JSON response with the exact production diagnostics, and shared
    # shader requests must be compiled only once.
    shader_root = root / 'shader-invalid'
    shutil.copytree(created, shader_root, ignore=shutil.ignore_patterns('.noveltea'))
    with (shader_root / 'project.yaml').open('a', encoding='utf-8') as manifest:
        manifest.write('\nentrypoint:\n  kind: room\n  id: witness-room\n')
    (shader_root / 'records/materials').mkdir(parents=True, exist_ok=True)
    (shader_root / 'shaders').mkdir(parents=True, exist_ok=True)
    for material_name in ('engine2d-draw-contract.yaml', 'lab-inherited.yaml', 'lab-strong.yaml'):
        shutil.copy2(feature_lab / 'records/materials' / material_name,
                     shader_root / 'records/materials' / material_name)
    shutil.copy2(feature_lab / 'shaders/engine2d-draw-contract.fs.sc',
                 shader_root / 'shaders/engine2d-draw-contract.fs.sc')
    shader_file = shader_root / 'shaders/engine2d-draw-contract.fs.sc'
    source_text = shader_file.read_text()
    assert 'uniform vec4 u_strength;' in source_text
    shader_file.write_text(source_text.replace('uniform vec4 u_strength;',
                                               'uniform vec3 u_strength;'))
    invalid_shader = envelope('--project', str(shader_root), 'validate', code=6, timeout=180)
    shader_errors = [d for d in invalid_shader['diagnostics']
                     if d['code'] == 'native.shader.contract_violation']
    assert len(shader_errors) == 1
    assert shader_errors[0]['message'].startswith("Author Material uniform 'u_strength'")
    # A watcher may lose its proof during a cold validation (notably a Windows
    # USN journal under unrelated volume activity). A stable invalid shader
    # must still produce its authored diagnostic after fresh source recovery.
    recovered = subprocess.run(
        [str(installed), '--json', '--project', str(shader_root), 'validate'],
        cwd=root, env={**environment, 'NOVELTEA_CLI_CERTIFICATION': '1',
                       'NOVELTEA_CLI_CERTIFICATION_LOSE_WATCHER_ONCE': '1'},
        capture_output=True, text=True, timeout=180)
    assert recovered.returncode == 6, recovered
    assert recovered.stderr == '', recovered.stderr
    assert json.loads(recovered.stdout) == invalid_shader, recovered.stdout
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(shader_root),
             'validate'], cwd=root, env=environment, capture_output=True, text=True, timeout=180)
        assert reference.returncode == 6
        assert invalid_shader == json.loads(reference.stdout)
    print('Native CLI shader-compiler error parity and strict JSON passed.')

    shader_manifest = shader_root / 'project.yaml'
    original_shader_manifest = shader_manifest.read_text()
    shader_manifest.write_text(with_distribution_notice(
        original_shader_manifest, 'notes/DOESNOTEXIST.md'))
    mixed_shader = envelope('--project', str(shader_root), 'validate', code=6, timeout=180)
    assert {'WORKSPACE_SOURCE_READ', 'authoring.distribution-notice.invalid',
            'native.shader.contract_violation'} <= {
                d['code'] for d in mixed_shader['diagnostics']}, mixed_shader
    shader_manifest.write_text(original_shader_manifest)

    # A successful compile can still change a Material's reflected interface.
    # The same shared program may belong to several Materials with distinct
    # authored overrides; each must retain its own warning and source owner.
    shader_file.write_text(source_text.replace('uniform vec4 u_strength;', '')
                           .replace('u_strength.x', '0.25'))
    orphaned = envelope('--project', str(shader_root), 'validate', timeout=180)
    orphan_warnings = [d for d in orphaned['diagnostics']
                       if d['code'] == 'shader.material_project']
    assert len(orphan_warnings) == 3
    assert all('is not present in the reflected shader interface and remains orphaned.'
               in d['message'] for d in orphan_warnings)
    if len(sys.argv) > 3:
        reference = subprocess.run(
            [str(Path(sys.argv[3]).resolve()), '--json', '--project', str(shader_root),
             'validate'], cwd=root, env=environment, capture_output=True, text=True, timeout=180)
        assert reference.returncode == 0
        assert orphaned == json.loads(reference.stdout)
    print('Native CLI reflected Material warnings match production.')

    if len(sys.argv) > 3:
        oracle = Path(sys.argv[3]).resolve()
        cases = [
            ['--help'], ['--json', '--help'], ['--version'], ['--json', '--version'],
            ['--wat'], ['--json', '--wat'], ['--json', '--project'],
            ['--json', '--no-daemon', '--no-daemon'], ['--json', 'bogus'],
            ['--json', '--no-daemon', '--project', str(project), *inspect],
            ['--json', '--no-daemon', '--project', str(project), *inspect, '--provenance'],
            ['--no-daemon', '--project', str(project), *inspect],
            ['--json', '--project', str(project), 'entity', 'inspect', 'rooms', 'absent-room'],
            ['--json', *selected],
            ['--json', '--project', str(created), 'validate'],
            ['--json', '--project', str(created), 'fmt', '--check'],
            ['--json', '--project', str(created), 'asset', 'audit'],
            ['--json', '--project', str(created), 'localization', 'sync', '--dry-run'],
            ['--json', '--project', str(created), 'localization', 'view', 'en'],
            ['--json', '--project', str(created), 'localization', 'reconcile'],
            ['--json', '--project', str(created), 'usages', 'rooms', 'missing-room'],
        ]
        for args in cases:
            native = run(*args)
            reference = subprocess.run([str(oracle), *args], cwd=root, env=environment,
                                       capture_output=True, text=True, timeout=60)
            assert native.returncode == reference.returncode, (args, native, reference)
            assert native.stderr == reference.stderr, (args, native.stderr, reference.stderr)
            if '--json' in args:
                assert json.loads(native.stdout) == json.loads(reference.stdout), (args, native.stdout, reference.stdout)
            else:
                assert native.stdout == reference.stdout, (args, native.stdout, reference.stdout)
        print(f'Installed production CLI differential passed: {len(cases)} cases.')
    print('Native CLI parsing, diagnostics and native Project inspection contracts passed.')
