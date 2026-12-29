"""Exercise #546 commands through a relocated standalone executable, without JS."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary, source = map(Path, sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='noveltea-agent-native-') as temporary:
    root = Path(temporary)
    installed = root / binary.name
    shutil.copy2(binary, installed)
    env = {**os.environ, 'PATH': str(root), 'NOVELTEA_NO_DAEMON': '1'}
    # Discovery tests must start without the CI-wide pinned media override.
    # The cases below explicitly install either a mock override or a bundled tool.
    env.pop('NOVELTEA_FFMPEG', None)

    def run(*args, environment=env, cwd=root):
        return subprocess.run([str(installed), *args], cwd=cwd, env=environment,
                              capture_output=True, text=True, timeout=90)

    def json_cli(*args, expected=0, environment=env, cwd=root):
        result = run('--json', *args, environment=environment, cwd=cwd)
        assert result.returncode == expected, (args, result)
        assert result.stderr == '', (args, result.stderr)
        assert len(result.stdout.splitlines()) == 1, (args, result.stdout)
        value = json.loads(result.stdout)
        assert value['success'] == (expected == 0) and value['exitCode'] == expected
        assert value['protocolVersion'] == 1
        return value

    project = root / 'project'
    json_cli('project', 'create', str(project), '--name', 'Standalone Kit')
    first = json_cli('--project', str(project), 'agent', 'sync')
    assert first['agentKitChanged'] is True
    assert first['agentGuidePath'] == str(project / '.noveltea/agent/GUIDE.md')
    agent = project / '.noveltea/agent'
    manifest = json.loads((agent / 'manifest.json').read_text())
    assert manifest['schema'] == 'noveltea.agent-kit.manifest'
    assert manifest['cliVersion'] == (source / 'VERSION').read_text().strip()
    assert manifest['projectWorkspaceVersion'] == 1
    assert 'sources' in manifest['provenance'] and 'documents' in manifest['provenance']
    assert set(manifest['provenance']['documents']) >= {'GUIDE.md', 'technical/LUA.md', 'technical/STAGE_CONTROLLERS.md'}
    files = manifest['files']
    for example, witness in {
        'stage-activity-puzzle': 'scripts/activity.lua',
        'custom-dialogue-layout': 'records/layouts/reader/layout.rml',
        'model-articulation': 'scripts/animation-control.lua',
        'audio-voice-speech': 'records/scenes/start.yaml',
        'composition-inputs': 'records/scenes/storm.yaml',
    }.items():
        recipe = f'examples/{example}.md'
        assert recipe in files, recipe
        original = source / 'tests/doc-examples' / example / witness
        assert original.read_text() in (agent / recipe).read_text(), recipe
    assert len(files) > 40
    assert 'reference' in '/'.join(files) and 'schemas' in '/'.join(files)
    for name, fingerprint in files.items():
        path = agent / name
        assert path.is_file(), name
        assert fingerprint == 'sha256:' + hashlib.sha256(path.read_bytes()).hexdigest(), name
    assert (agent / 'GUIDE.md').read_bytes() == (source / 'editor/agent-kit/GUIDE.md').read_bytes()
    active_text = agent / 'technical/ACTIVE_TEXT.md'
    assert active_text.read_bytes() == (source / 'editor/agent-kit/technical/ACTIVE_TEXT.md').read_bytes()
    assert '[font=family-id]' in active_text.read_text()
    assert 'technical/ACTIVE_TEXT.md' in (agent / 'reference/common.md').read_text()
    assert {'reference/materials.md', 'reference/rmlui-data-model.md', 'reference/lua-api.md', 'reference/stage-controller-api.md', 'reference/stage-attachments.md', 'reference/cli.md', 'types/noveltea.lua', 'technical/STAGE_CONTROLLERS.md'} <= files.keys()
    assert 'shell_set_subtitle_scale' in (agent / 'reference/rmlui-data-model.md').read_text(encoding='utf-8')
    lua_ref = (agent / 'reference/lua-api.md').read_text(encoding='utf-8')
    controller_ref = (agent / 'reference/stage-controller-api.md').read_text(encoding='utf-8')
    controller_guide = (agent / 'technical/STAGE_CONTROLLERS.md').read_text(encoding='utf-8')
    lua_stubs = (agent / 'types/noveltea.lua').read_text(encoding='utf-8')
    assert 'noveltea.presentation.play_video' in lua_ref
    assert 'noveltea.presentation.stage_playback' in lua_ref
    assert 'composition_instances' in lua_ref and 'ModelCommand' in lua_ref
    assert 'hooks.register(' in lua_ref and 'import(module_id:' in lua_ref
    assert '---@field composition_instances? string[][]' in lua_stubs
    assert '---@param options? AudioPlayOptions' in lua_stubs
    assert 'Game.ui.submit_command_builder' in lua_ref
    assert 'Game.shell.create_profile' in lua_ref
    assert '## Budgets {#budgets}' in controller_ref
    assert 'StageControllerAmbient' in controller_guide
    assert '---@meta' in lua_stubs
    assert 'function noveltea.presentation.play_video(' in lua_stubs
    assert '---@class ControllerContext' in lua_stubs
    assert '---@class StageControllerModule' in lua_stubs
    assert 'u_tint' in (agent / 'reference/materials.md').read_text(encoding='utf-8')
    assert (source / 'tools/editor_tool/native_cli_help.txt').read_text(encoding='utf-8').strip() in (
        agent / 'reference/cli.md').read_text(encoding='utf-8')
    assert '"y":' in (agent / 'reference/records/stages.md').read_text(encoding='utf-8')
    assert json_cli('--version')['buildIdentity']

    # A markup diagnostic must lead the agent to editable source and the
    # installed grammar, rather than to a compiled catalog index.
    shutil.copytree(binary.parent / 'assets/system/fonts', root / 'assets/system/fonts')
    markup_project = root / 'markup-project'
    shutil.copytree(source / 'tests/projects/spatial-reference-a', markup_project,
                    ignore=shutil.ignore_patterns('.noveltea'))
    stage = markup_project / 'records/stages/layered.yaml'
    stage_source = stage.read_text()
    text_node = '''    - id: bad-text
      text:
        content: {text: "[f=sys]Sample[/f]", markup: active-text}
        bounds: {x: 0, "y": 0, width: 400, height: 100}
'''
    stage.write_text(stage_source + text_node.replace(
        '      text:', '      visualColor: "#ffffff"\n      text:').replace('[f=sys]Sample[/f]', 'Sample'))
    invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
    conflict = next(d for d in invalid['diagnostics']
                    if d['code'] == 'semantic.spatial.attachment_conflict')
    assert 'visualColor and text' in conflict['message'], conflict
    # One gridMesh field: 16-bit vertex limit on an eligible Visual, and no other host.
    for drawable, accepted, rejected in (
            ('visualColor: "#ffffff"', '{columns: 255, rows: 254}', '{columns: 255, rows: 255}'),
            ('flatten: true', '{columns: 254, rows: 254}', '{columns: 255, rows: 255}'),
            ('visible: true', None, '{columns: 2, rows: 2}')):
        grid_node = f'    - id: grid\n      {drawable}\n      gridMesh: '
        if drawable.startswith('visualColor'):
            grid_node = grid_node.replace(
                '      gridMesh', '      bounds: {x: 0, "y": 0, width: 4, height: 4}\n      gridMesh')
        if accepted:
            stage.write_text(stage_source + grid_node + accepted + '\n')
            json_cli('--project', str(markup_project), 'validate')
        stage.write_text(stage_source + grid_node + rejected + '\n')
        invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
        assert any(d.get('path', '').endswith('/gridMesh') for d in invalid['diagnostics']), invalid
    stage.write_text(stage_source + text_node)
    invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
    diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
    assert diagnostic['sourceUrl'] == 'project:/records/stages/layered.yaml', diagnostic
    assert diagnostic['path'] == '/stages/layered/data/nodes/@bad-text/text/content/source/text'
    assert diagnostic['line'] == len(stage_source.splitlines()) + 3, diagnostic
    assert 'technical/ACTIVE_TEXT.md' in diagnostic['message'], diagnostic
    message_id = '17111111-1111-4111-8111-111111111111'
    message_file = markup_project / 'i18n/messages.yaml'
    message_source = message_file.read_text().replace('messages: {}', f'''messages:
  {message_id}:
    kind: named
    key: markup.sample
    source: "[f=sys]Sample[/f]"''')
    message_file.write_text(message_source)
    stage.write_text(stage_source + text_node.replace('text: "[f=sys]Sample[/f]"',
                                                       'localized: markup.sample'))
    invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
    diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
    assert diagnostic['sourceUrl'] == 'project:/i18n/messages.yaml', diagnostic
    assert diagnostic['path'] == f'/localization/messages/{message_id}/source', diagnostic
    message_file.write_text(message_source.replace('[f=sys]Sample[/f]', '[font=sys]Sample[/font]'))
    with (markup_project / 'i18n/project.yaml').open('a') as locales:
        locales.write('  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n'
                      '  fr-CA:\n    supported: true\n    parentLocale: fr\n    fontStack: null\n')
    translation = markup_project / 'i18n/locales/fr.yaml'
    translation.parent.mkdir(exist_ok=True)
    translation.write_text(f'''{message_id}:
  origin: human
  review: needs-review
  sourceFingerprint: fnv1a:00000000000000000000000000000000
  text: "[f=sys]Sample[/f]"
''')
    invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
    diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
    assert diagnostic['sourceUrl'] == 'project:/i18n/locales/fr.yaml', diagnostic
    assert diagnostic['path'] == f'/localization/translations/fr/{message_id}/text', diagnostic
    # Inline icons are subject to the same grammar and source-location contract,
    # including the typed Image reference check across authored locale catalogs.
    data_record = markup_project / 'records/assets/icon-data.yaml'
    data_source = markup_project / 'assets/data/icon-data.json'
    data_source.parent.mkdir(exist_ok=True)
    data_source.write_text('{}\n')
    data_record.write_text('''id: icon-data
label: Non-image icon control
data:
  kind: data
  source: {type: project-file, path: assets/data/icon-data.json}
  mimeType: application/json
  extension: .json
  imageMetadata: null
''')
    valid_message = message_source.replace('[f=sys]Sample[/f]', '[icon=white scale=1.5]')
    message_file.write_text(valid_message)
    valid_translation = translation.read_text().replace('[f=sys]Sample[/f]', '[icon=red]')
    translation.write_text(valid_translation)
    json_cli('--project', str(markup_project), 'validate')
    for invalid_icon in ('[icon=missing-image]', '[icon=icon-data]',
                         '[icon=red scale=nan]', '[icon=red][/icon]'):
        translation.write_text(valid_translation.replace('[icon=red]', invalid_icon))
        invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
        diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
        assert diagnostic['sourceUrl'] == 'project:/i18n/locales/fr.yaml', diagnostic
        assert diagnostic['path'] == f'/localization/translations/fr/{message_id}/text', diagnostic
    translation.write_text(valid_translation)
    message_file.write_text(valid_message.replace('[icon=white scale=1.5]', '[icon=icon-data]'))
    invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
    diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
    assert diagnostic['sourceUrl'] == 'project:/i18n/messages.yaml', diagnostic
    assert diagnostic['path'] == f'/localization/messages/{message_id}/source', diagnostic
    message_file.write_text(valid_message)
    stage.write_text(stage_source + text_node.replace('[f=sys]Sample[/f]', '[icon=red]'))
    json_cli('--project', str(markup_project), 'validate')
    for invalid_icon in ('[icon=missing-image]', '[icon=icon-data]'):
        stage.write_text(stage_source + text_node.replace('[f=sys]Sample[/f]', invalid_icon))
        invalid = json_cli('--project', str(markup_project), 'validate', expected=4)
        diagnostic = next(d for d in invalid['diagnostics'] if d['code'] == 'rich_text.invalid_tag')
        assert diagnostic['sourceUrl'] == 'project:/records/stages/layered.yaml', diagnostic
        assert diagnostic['path'] == '/stages/layered/data/nodes/@bad-text/text/content/source/text'
    assert (agent / 'guides').is_dir()
    assert not (agent / 'concepts').exists()
    assert {
        'guides/project-model.md',
        'guides/spatial-and-3d.md',
        'guides/stage-controllers.md',
        'guides/interactions.md',
        'guides/story-and-vn.md',
        'guides/audio-and-video.md',
        'guides/presentation-and-localization.md',
        'guides/authored-tests.md',
        'workflows/AUTHORING.md',
        'technical/SHADERS.md',
    } <= files.keys()
    assert 'typography.yaml' in (agent / 'workflows/AUTHORING.md').read_text(encoding='utf-8')
    assert 'Cinematic Playback' in (agent / 'guides/audio-and-video.md').read_text(encoding='utf-8')
    assert 'verify-spatial' in (agent / 'guides/authored-tests.md').read_text(encoding='utf-8')
    # Verify relative Markdown links across generated Agent Kit documents resolve inside the synced kit.
    import re
    link_re = re.compile(r'\[[^\]]+\]\(([^)#]+)(?:#[^)]*)?\)')
    for rel in ('GUIDE.md', *(f for f in files if f.startswith(('guides/', 'workflows/', 'technical/SHADERS.md')))):
        doc = agent / rel
        text = doc.read_text(encoding='utf-8')
        for target in link_re.findall(text):
            if target.startswith(('http://', 'https://', 'mailto:')):
                continue
            resolved = (doc.parent / target).resolve()
            assert resolved.exists(), (rel, target, resolved)
            assert resolved.is_relative_to(agent.resolve()), (rel, target, resolved)
    assert (agent / 'system-layouts/manifest.json').is_file()
    layout = json.loads((agent / 'system-layouts/manifest.json').read_text())
    assert layout['roles']['title']['authoringUrl'] == 'system|/ui/title/default-title.rml'
    assert layout['roles']['debug-overlay']['builtinFallback'] is False
    assert layout['baselines']['implicit'] is True
    assert set(layout['contextual']) == {'verb-menu', 'inventory', 'vn-controls'}
    indexed = {layer['path'] for layer in layout['baselines']['cascade'] if 'path' in layer}
    for entry in (*layout['roles'].values(), *layout['contextual'].values()):
        if entry['document']:
            indexed.add(entry['document'])
        indexed.update(entry['supportingFiles'])
    assert indexed == {path.relative_to(source / 'engine/assets/system').as_posix()
                       for path in (source / 'engine/assets/system/ui').rglob('*') if path.is_file()}

    assert 'agentBootstrapStatus' in first
    again = json_cli('--project', str(project), 'agent', 'sync')
    assert again['agentKitChanged'] is False
    (agent / 'GUIDE.md').write_text('tampered')
    (agent / 'unknown.txt').write_text('unexpected')
    repaired = json_cli('--project', str(project), 'agent', 'sync')
    assert repaired['agentKitChanged'] is True
    assert not (agent / 'unknown.txt').exists()
    assert (agent / 'GUIDE.md').read_bytes() == (source / 'editor/agent-kit/GUIDE.md').read_bytes()

    # --fix owns only the managed marker region, and repeated repair is stable.
    instructions = project / 'AGENTS.md'
    if instructions.exists():
        instructions.unlink()
    no_fix = json_cli('--project', str(project), 'agent', 'sync')
    assert no_fix['agentBootstrapStatus'] == 'missing'
    assert no_fix['diagnostics'][0]['code'] == 'AGENT_BOOTSTRAP_MISSING'
    fixed = json_cli('--project', str(project), 'agent', 'sync', '--fix')
    assert fixed['agentBootstrapStatus'] == 'current'
    assert fixed['agentBootstrapChanged'] is True
    assert instructions.read_text().startswith('# NovelTea Project\n')
    assert instructions.read_text().index('NOVELTEA_CLI') < instructions.read_text().index('noveltea agent sync')
    assert json_cli('--project', str(project), 'agent', 'sync', '--fix')[
        'agentBootstrapChanged'] is False
    instructions.write_text('# My title\n\n<!-- noveltea:managed-agent-bootstrap:start -->\nold\n'
                            '<!-- noveltea:managed-agent-bootstrap:end -->\n\ncustom notes\n')
    fixed = json_cli('--project', str(project), 'agent', 'sync', '--fix')
    assert fixed['agentBootstrapChanged'] is True
    assert instructions.read_text().endswith('custom notes\n')
    instructions.write_bytes(b'\xef\xbb\xbf\r\n# Team Project\r\n\r\nTeam rules.\r\n')
    json_cli('--project', str(project), 'agent', 'sync', '--fix')
    repaired_text = instructions.read_bytes()
    assert repaired_text.startswith(b'\xef\xbb\xbf\r\n# Team Project\r\n\r\n')
    assert repaired_text.endswith(b'\r\nTeam rules.\r\n')
    assert b'<!-- DO NOT EDIT THIS BLOCK. -->\r\n' in repaired_text
    if os.name != 'nt' and os.geteuid() != 0:
        # An unwritable directory must not permit an in-place truncation of
        # the otherwise writable user-owned AGENTS.md on an attempted repair.
        original = instructions.read_bytes()
        instructions.write_text(
            '<!-- noveltea:managed-agent-bootstrap:start -->\noutdated\n'
            '<!-- noveltea:managed-agent-bootstrap:end -->\ncustom notes\n')
        expected = instructions.read_bytes()
        project.chmod(0o555)
        try:
            blocked = json_cli('--project', str(project), 'agent', 'sync', '--fix', expected=5)
            assert blocked['diagnostics'][0]['code'] == 'AGENT_SYNC_MUTATION_FAILED'
            assert instructions.read_bytes() == expected
        finally:
            project.chmod(0o755)
        instructions.write_bytes(original)
    instructions.write_text('<!-- noveltea:managed-agent-bootstrap:start -->\nmalformed')
    failure = json_cli('--project', str(project), 'agent', 'sync', '--fix', expected=5)
    assert failure['diagnostics'][0]['code'] == 'AGENT_BOOTSTRAP_MANUAL_REPAIR_REQUIRED'
    assert failure['agentBootstrapStatus'] == 'malformed'
    assert instructions.read_text().endswith('malformed')
    assert json_cli('--project', str(root), 'agent', 'sync', expected=3)[
        'diagnostics'][0]['code'] == 'WORKSPACE_NOT_FOUND'
    assert json_cli('--project', str(project), 'agent', 'sync', '--wrong', expected=2)[
        'diagnostics'][0]['code'] == 'CLI_USAGE'
    print('Relocated native Agent Kit, manifests, hashes, idempotency, bootstrap passed.')

    # Projectless commands must not call into JS or require Project discovery.
    for command in ['status', 'stop']:
        reply = json_cli('daemon', command)
        assert isinstance(reply['daemon']['running'], bool)
        assert reply['daemon']['protocol'] == 1
        assert reply['daemon']['state'] in ('stopped', 'starting', 'running', 'draining', 'ready')
    assert json_cli('--project', str(project), 'daemon', 'status', expected=2)[
        'diagnostics'][0]['code'] == 'CLI_USAGE'
    assert json_cli('daemon', 'bogus', expected=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    assert json_cli('media-tool', 'check', '--extra', expected=2)[
        'diagnostics'][0]['code'] == 'CLI_USAGE'
    assert json_cli('media-tool', 'check', expected=6)['diagnostics'][0]['code'] == 'media.tool'
    assert json_cli('media-tool', 'check', expected=6, environment={
        **env, 'NOVELTEA_FFMPEG': 'relative/path'
    })['diagnostics'][0]['message'].startswith('NOVELTEA_FFMPEG must name an absolute')
    for name in ['shaderc', 'texturec']:
        raw = run(name, '--help')
        assert raw.returncode == 1 and raw.stderr == '', (name, raw)
        assert f'Usage: {name}' in raw.stdout
        assert 'NovelTea headless CLI' not in raw.stdout
        # Raw tool arguments remain opaque to NovelTea, including switches
        # that would otherwise be interpreted as position-independent globals.
        for raw_options in [('--version',), ('--json',), ('--no-daemon',),
                            ('--project', 'not-a-project'), ('--', '--help')]:
            forwarded = run(name, *raw_options)
            assert 'CLI_USAGE' not in forwarded.stderr, (name, raw_options, forwarded)
            assert 'NovelTea headless CLI' not in forwarded.stdout, (name, raw_options, forwarded)
    if os.name != 'nt':
        mock = root / 'ffmpeg'
        mock.write_text('#!/bin/sh\ncase "$1" in\n-version) echo "ffmpeg version 15.1 test" ;;\n'
                        '-hide_banner) case "$2" in\n'
                        '-encoders) printf "libaom-av1 libvpx-vp9\\n" ;;\n'
                        '-protocols) printf "file pipe\\n" ;;\nesac ;;\nesac\n')
        mock.chmod(0o755)
        good = json_cli('media-tool', 'check', environment={
            **env, 'NOVELTEA_FFMPEG': str(mock)
        })
        assert good['tool'] == {
            'bundled': False, 'executable': str(mock), 'release': None, 'version': '15.1'
        }
        assert run('media-tool', 'check', environment={
            **env, 'NOVELTEA_FFMPEG': str(mock)
        }).stdout == f'FFmpeg 15.1: {mock}\n'
        mock.write_text('#!/bin/sh\necho "ffmpeg version 15.1 test"\n')
        mock.chmod(0o755)
        assert 'missing encoder' in json_cli('media-tool', 'check', expected=6, environment={
            **env, 'NOVELTEA_FFMPEG': str(mock)
        })['diagnostics'][0]['message']
        # The default path comes from the relocated executable, not cwd or source checkout.
        bundled = root / 'tools/ffmpeg/bin/ffmpeg'
        bundled.parent.mkdir(parents=True)
        bundled.write_text(
            '#!/bin/sh\ncase "$1" in\n'
            '-version) printf "ffmpeg version 9.0.1\\n'
            '--disable-gpl --disable-nonfree --disable-version3 --disable-network\\n'
            '--enable-libaom --enable-libvpx --enable-libwebp --enable-libzimg\\n" ;;\n'
            '-hide_banner) case "$2" in\n'
            '-encoders) printf "libaom-av1 libvpx-vp9 libwebp_anim\\n" ;;\n'
            '-protocols) printf "file pipe\\n" ;;\nesac ;;\nesac\n'
        )
        bundled.chmod(0o755)
        tool = json_cli('media-tool', 'check')['tool']
        assert tool == {
            'bundled': True, 'executable': str(bundled),
            'release': 'ffmpeg-r3', 'version': '9.0.1'
        }
    print('Relocated native daemon and FFmpeg projectless contracts passed.')
