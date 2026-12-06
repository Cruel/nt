"""Public native CLI acceptance against the pinned canonical Story, without a Project."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary = Path(sys.argv[1]).resolve()
source = Path(sys.argv[2]).resolve()
contract = json.loads((source / 'tools/narrative/generated/contract.json').read_text(encoding='utf-8'))
header = (source / 'tools/narrative/generated/contract.hpp').read_text(encoding='utf-8')
embedded = json.loads(header.split('R"NTCATALOG(', 1)[1].split(')NTCATALOG"', 1)[0])
assert embedded == {'revision': contract['revision'], 'record': contract['record']}
assert contract['repository'] == 'Cruel/noveltea-skills'


def snapshot(root):
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file() and not p.is_symlink()}


with tempfile.TemporaryDirectory(prefix='nt-narrative-') as temporary:
    root = Path(temporary)
    story = root / 'standalone story'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', story)
    env = dict(os.environ, NOVELTEA_USER_CONFIG_ROOT=str(root / 'no-config'))

    def validate(path=story, code=0, *extra, compact=False):
        if not compact and "--full" not in extra and "--position" not in extra:
            extra = (*extra, "--full")
        result = subprocess.run([str(binary), '--json', 'narrative', 'validate', str(path), *extra],
                                cwd=root, env=env, capture_output=True, encoding='utf-8')
        assert result.returncode == code, (result.returncode, result.stdout, result.stderr)
        assert not result.stderr, result.stderr
        value = json.loads(result.stdout)
        assert value['protocolVersion'] == 1
        assert value['success'] == (code == 0)
        return value

    before = snapshot(root)
    report = validate()
    assert report['diagnostics'] == []
    # Global switches are position-independent, including after a positional root.
    for arguments in [
        ['narrative', 'validate', str(story), '--json'],
        ['narrative', '--json', 'validate', str(story)],
        ['--no-daemon', 'narrative', 'validate', str(story), '--json'],
        ['narrative', 'validate', '--json', str(story), '--no-daemon'],
    ]:
        positioned = subprocess.run([str(binary), *arguments, '--full'], cwd=root, env=env,
                                    capture_output=True, encoding='utf-8')
        assert (positioned.returncode, positioned.stderr) == (0, ''), positioned
        assert json.loads(positioned.stdout)['catalog'] == report['catalog']
    repeated = subprocess.run([str(binary), 'narrative', '--json', 'validate',
                               str(story), '--json'], cwd=root, env=env,
                              capture_output=True, encoding='utf-8')
    assert repeated.returncode == 2 and repeated.stderr == ''
    assert json.loads(repeated.stdout)['diagnostics'][0]['message'] == (
        "Global option '--json' may be supplied only once.")
    assert len(report['catalog']['records']) == 36
    assert report['catalog']['coverage']['minimumProgress'] == 'declared-milestones-reachable'
    coverage = report['catalog']['coverage']
    event = 'event.present-evidence'
    detail = validate(story, 0, '--detail', 'event', '--id', event, compact=True)['detail']
    assert detail['items'] == [r for r in coverage['eventProgress'] if r['id'] == event]
    assert detail['branchProgress'] == [r for r in coverage['branchProgress'] if r['event'] == event]
    assert detail['unverifiedBranches'] == [r for r in coverage['unverifiedBranches'] if r['id'] == event]
    assert detail['search'] == coverage['search']
    for kind, group in (('milestone-routes', 'milestoneRoutes'), ('puzzle', 'puzzleSolutions')):
        row = coverage[group][0]
        selected = validate(story, 0, '--detail', kind, '--id', row['id'], compact=True)['detail']
        assert selected['items'] == [row]
    missing = validate(story, 1, '--detail', 'event', '--id', 'event.absent', compact=True)
    assert missing['detail']['selection']['status'] == 'no-match'
    assert any(d['code'] == 'invalid-detail-selection' for d in missing['diagnostics'])
    for flags in (('--detail', 'event'), ('--detail', 'impact-index'),
                  ('--detail', 'obligations'), ('--detail', 'event', '--id', event, '--full'),
                  ('--detail', 'event', '--id', event, '--position', 'narrative-position.foo')):
        validate(story, 2, *flags, compact=True)
    assert snapshot(root) == before
    assert not (root / 'no-config').exists()
    duplicate = root / 'duplicate-event'
    shutil.copytree(story, duplicate)
    shutil.copyfile(duplicate / 'events/present-evidence.md', duplicate / 'events/copy.md')
    duplicate_full = validate(duplicate, 1)
    duplicate_detail = validate(duplicate, 1, '--detail', 'event', '--id', event,
                                compact=True)
    assert duplicate_detail['detail']['selection']['status'] == 'ambiguous'
    assert duplicate_detail['detail']['items'] == []
    assert [d for d in duplicate_detail['diagnostics'] if d['code'] != 'invalid-detail-selection'] == duplicate_full['diagnostics']
    print('Standalone narrative positive/read-only contract passed.')

    def digest(value):
        return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=False).encode()).hexdigest()

    def project(value):
        if isinstance(value, list):
            return [project(v) for v in value]
        if isinstance(value, dict):
            return {k: project(v) for k, v in value.items()
                    if k not in ('keys', 'pointer', 'action', 'witness', 'branches', 'chronologyLayer')}
        return value

    suite = json.loads((source / 'tests/fixtures/narrative/conformance.json').read_text(encoding='utf-8'))
    assert suite['revision'] == contract['revision'] == report['catalog']['contractRevision']
    failures = []
    for case in suite['cases']:
        candidate = root / case['name']
        shutil.copytree(source / 'tests/fixtures/narrative' / case['fixture'], candidate)
        for path, text in case['patches'].items():
            (candidate / path).write_bytes(text.encode('utf-8'))
        expected = case['expected']
        actual = validate(candidate, 1 if expected['diagnostics'] else 0)['catalog']
        diagnostics = [{k: d[k] for k in ('code', 'path', 'line', 'column')} for d in actual['diagnostics']]
        order = lambda d: (d['code'], d['path'], d['line'], d['column'])
        differences = []
        if sorted(diagnostics, key=order) != sorted(expected['diagnostics'], key=order):
            differences.append(('diagnostics', diagnostics, expected['diagnostics']))
        if digest(actual['records']) != expected['recordsHash']:
            differences.append(('records',))
        # The upstream oracle predates native-only chronology presentation.
        projected = project(actual['coverage'])
        projected['eventProgress'].sort(key=lambda row: row['path'])
        if digest(projected) != expected['coverageHash']:
            differences.append(('coverage',))
        if differences:
            failure_path = Path(tempfile.gettempdir()) / ('nt-narrative-' + case['name'] + '-actual.json')
            failure_path.write_text(json.dumps(actual, indent=2))
            failures.append((case['name'], differences, str(failure_path)))
    assert not failures, failures
    print(f"Pinned upstream conformance passed: {len(suite['cases'])} positive/negative catalogs.")

    # No parent Project discovery, even when the nearest project.yaml is corrupt.
    (root / 'project.yaml').write_text('invalid: [project')
    (story / 'ignored.txt').write_text('not a record')
    if os.name != 'nt':
        (story / 'ignored.md').symlink_to(root / 'project.yaml')
        (story / 'loop').symlink_to(root, target_is_directory=True)
    unchanged = snapshot(root)
    assert validate()['catalog']['coverage'] == report['catalog']['coverage']
    assert snapshot(root) == unchanged
    missing = validate(root / 'missing', 1)
    assert any(d['code'] == 'io' and d['line'] == 1 for d in missing['diagnostics'])

    for args in [[], [str(story), '--base'], ['--wat'], [str(story), 'extra']]:
        result = subprocess.run([str(binary), '--json', 'narrative', 'validate', *args],
                                cwd=root, env=env, capture_output=True, encoding='utf-8')
        assert result.returncode == 2 and not result.stderr
        assert json.loads(result.stdout)['diagnostics'][0]['code'] == 'CLI_USAGE'
    assert validate(story, 2, '--project', str(root))['diagnostics'][0]['code'] == 'CLI_USAGE'

    small = root / 'small'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/01-foundation', small)
    record = small / 'creative-direction/harbor.md'
    original = record.read_text(encoding='utf-8')
    for content, expected in [
        ('not frontmatter', 'frontmatter'),
        ('---\n---\nProse', 'schema'),
        ('---\ninvalid: [\n---\nProse', 'yaml'),
        (original.replace('title:', 'title: duplicated\ntitle:'), 'yaml'),
        (original.replace('title: The Harbor Warning', 'title: !unsupported text'), 'yaml'),
        (original.replace('title: The Harbor Warning', '!unsupported title: The Harbor Warning'), 'yaml'),
        (original.replace('title: The Harbor Warning', 'title: &name text\ntone: *name').replace('tone: Urgent and compassionate\n', ''), 'yaml'),
    ]:
        record.write_text(content)
        value = validate(small, 1)
        assert any(d['code'] == expected and d['line'] >= 1 and d['column'] >= 1 for d in value['diagnostics']), value
    record.write_bytes(original.encode('utf-8') + b'\xff')
    assert any(d['code'] == 'io' for d in validate(small, 1)['diagnostics'])
    record.write_bytes(original.replace('\n', '\r\n').encode())
    validate(small)
    record.write_text(original + '\n' + 'Long readable prose. ' * 100000)
    validate(small)
    record.write_text(original)

    # Search exhaustion must never become an impossibility/universal-state claim.
    for i in range(13):
        (small / f'event-{i}.md').write_text(f'''---
schema: '0.1'
type: event
id: event.independent-{i}
title: Independent Event
status: draft
decisions: []
participants: []
arcs: []
consequences: [Something happens]
after: []
prerequisites:
  any_of:
    - completed: []
      not_completed: []
steps: []
---
Independent fictional occurrence.
''')
    limited = validate(small)['catalog']['coverage']
    assert limited['search']['truncated'] is True
    assert all(e['status'] in ('reachable', 'unverified') for e in limited['eventProgress'])
    assert report['catalog']['authorization']['status'] == 'not-assessed'
    print('I/O, routing, YAML, read-only and bounded-search contracts passed.')

    # Context Manifest reuses native catalog parsing but never exports narrative text.
    def context(path, *options, code=0):
        run = subprocess.run([str(binary), '--no-daemon', '--json', 'narrative', 'context', str(path),
                              *options], cwd=root, env=env, capture_output=True, encoding='utf-8')
        assert run.returncode == code, (run.returncode, run.stdout, run.stderr)
        assert not run.stderr, run.stderr
        result = json.loads(run.stdout)
        assert result['protocolVersion'] == 1
        assert result['success'] == (code == 0)
        return result

    maya = root / 'maya-post-trial'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', maya)
    # Use the canonical Last Bell relationship/branch graph with an explicitly
    # resolved Maya/post-trial task, not an unparsed free-text query.
    renames = [('character.mara', 'character.maya'),
               ('event.question-ivo', 'event.post-trial'),
               ('narrative-position.after-question', 'narrative-position.post-trial')]
    for document in maya.rglob('*.md'):
        contents = document.read_text(encoding='utf-8')
        for before_id, after_id in renames:
            contents = contents.replace(before_id, after_id)
        document.write_text(contents, encoding='utf-8')
    original_snapshot = snapshot(maya)
    options = ('--kind', 'dialogue', '--id', 'character.maya', '--id', 'event.post-trial',
               '--position', 'narrative-position.post-trial', '--scope', 'related')
    manifest = context(maya, *options)['manifest']
    files = manifest['files']
    by_id = {item['id']: item for item in files}
    assert manifest['contractRevision'] == contract['revision']
    assert manifest['bounded'] == {'maxDepth': 2, 'maxFiles': 128, 'truncated': False}
    assert len(files) == len(by_id)
    assert {'character.maya', 'event.post-trial', 'narrative-position.post-trial'} <= by_id.keys()
    assert all(by_id[id]['priority'] == 'direct' for id in
               ('character.maya', 'event.post-trial', 'narrative-position.post-trial'))
    assert by_id['relationship.mara-ivo']['priority'] == 'conditional'
    assert by_id['creative-direction.last-bell']['priority'] == 'supplementary'
    assert 'world-entity.tide-well' not in by_id  # no recursive world-entity expansion
    assert any(reason['code'] == 'character-relationship' and
               reason['targetId'] == 'character.maya'
               for reason in by_id['relationship.mara-ivo']['inclusions'])
    assert any(reason['code'] == 'event-state-reference' and
               reason['targetId'] == 'choice-point.question-ivo'
               for reason in by_id['choice-point.question-ivo']['inclusions'])
    assert any(reason['code'] == 'position-event'
               for reason in by_id['event.post-trial']['inclusions'])
    for file in files:
        assert set(file) == {'path', 'id', 'sourceRevision', 'status', 'completeness',
                             'dependency', 'priority', 'inclusions'}
        assert file['status'] == 'draft'
        assert file['sourceRevision'].startswith('xxh3-128:')
        assert file['path'].endswith('.md') and not Path(file['path']).is_absolute()
    assert files == sorted(files, key=lambda f: (['direct', 'conditional', 'supplementary'].index(
        f['priority']), f['path']))
    assert context(maya, *options)['manifest'] == manifest
    assert snapshot(maya) == original_snapshot

    # The native request accepts the reviewer's 32 direct sources as one
    # deterministic Context Manifest, but must reject the 33rd explicitly.
    targets = [record['metadata']['id'] for record in report['catalog']['records']]
    assert len(targets) >= 33 and len(set(targets)) == len(targets)
    review = context(story, '--kind', 'review')['manifest']
    assert review['scope'] == 'focused' and not review['bounded']['truncated']
    assert {item['id'] for item in review['files']} == set(targets)
    assert review == context(story, '--kind', 'review', '--scope', 'focused')['manifest']
    help_text = subprocess.check_output([binary, 'narrative', 'context', '--help'], text=True)
    assert 'default focused' in help_text and 'only --kind review' in help_text
    for count in (16, 32):
        bounded_options = ('--kind', 'review', '--scope', 'focused',
                           *(argument for target in targets[:count]
                             for argument in ('--id', target)))
        bounded = context(story, *bounded_options)['manifest']
        direct = {item['id'] for item in bounded['files'] if item['priority'] == 'direct'}
        assert set(targets[:count]) <= direct
        assert bounded['bounded']['truncated'] is False
    overflow = context(story, '--kind', 'review',
                       *(argument for target in targets[:33]
                         for argument in ('--id', target)), code=2)
    assert overflow['diagnostics'] == [{
        'code': 'CLI_USAGE', 'severity': 'error', 'path': '/',
        'message': 'Narrative context accepts at most 32 IDs.'
    }]
    assert snapshot(maya) == original_snapshot

    focus = context(maya, '--kind', 'dialogue', '--id', 'event.post-trial',
                    '--scope', 'focused')['manifest']
    assert focus['bounded']['maxDepth'] == 1
    assert len(focus['files']) < len(files)
    assert 'creative-direction.last-bell' not in {f['id'] for f in focus['files']}
    assert 'body' not in json.dumps(manifest) and 'metadata' not in json.dumps(manifest)

    # Content revisions are read from raw Markdown bytes, not IDs, schemas or Git.
    selected = maya / by_id['event.post-trial']['path']
    selected.write_bytes(selected.read_bytes() + b'\nA changed line of dialogue.\n')
    changed = context(maya, *options)['manifest']
    updated = {f['id']: f for f in changed['files']}
    assert updated['event.post-trial']['sourceRevision'] != by_id['event.post-trial']['sourceRevision']
    assert {id: f['sourceRevision'] for id, f in updated.items() if id != 'event.post-trial'} == {
        id: f['sourceRevision'] for id, f in by_id.items() if id != 'event.post-trial'}
    assert [f['path'] for f in changed['files']] == [f['path'] for f in files]

    # Draft vs approved is explicit and never silently promoted to canon.
    selected.write_text(selected.read_text().replace('status: draft', 'status: approved'))
    approved = {f['id']: f for f in context(maya, *options)['manifest']['files']}
    assert approved['event.post-trial']['status'] == 'approved'
    assert approved['character.maya']['status'] == 'draft'

    partial = maya / 'characters/mara.md'
    partial.write_text(partial.read_text().replace('status: draft',
                                                 'status: draft\ncompleteness: partial'))
    incomplete = context(maya, *options)['manifest']
    assert any(item['code'] == 'partial-artifact' and item['id'] == 'character.maya'
               for item in incomplete['unresolved'])
    assert next(f for f in incomplete['files'] if f['id'] == 'character.maya')['dependency'] == 'incomplete'

    # A broken typed edge is diagnosable, not resolved through guesswork.
    selected.write_text(selected.read_text().replace('character.maya', 'character.unknown'))
    broken = context(maya, *options, code=1)
    assert any(d['code'] == 'broken-reference' for d in broken['diagnostics'])
    assert any(entry['code'] == 'unresolved-reference' and entry['id'] == 'character.unknown'
               for entry in broken['manifest']['unresolved'])

    invalid = context(story, '--kind', 'event', '--id', 'event.unknown', code=1)
    assert invalid['diagnostics'][0]['code'] == 'invalid-target-id'
    invalid_position = context(story, '--kind', 'dialogue', '--position',
                               'character.maya', code=1)
    assert invalid_position['diagnostics'][0]['code'] == 'invalid-position-id'
    for args in [('--kind', 'invalid', '--id', 'character.maya'),
                 ('--kind', 'dialogue'), ('--kind', 'dialogue', '--id', 'character.maya',
                                        '--scope', 'everything'),
                 ('--kind', 'dialogue', '--id', 'character.maya', '--wat', 'x'),
                 ('--kind', 'dialogue', '--id', 'character.maya', '--id'),
                 ('--kind', 'dialogue', '--id', 'character.maya', '--kind', 'dialogue')]:
        assert context(maya, *args, code=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    print('Context Manifest selection, witnesses, bounded traversal, status, revisions and errors passed.')

    def readiness(path, *options, code=0, compact=False):
        if not compact and '--full' not in options:
            options = (*options, '--full')
        run = subprocess.run([str(binary), '--json', 'narrative', 'readiness', str(path),
                              *options], cwd=root, env=env, capture_output=True, encoding='utf-8')
        assert run.returncode == code, (run.returncode, run.stdout, run.stderr)
        assert not run.stderr, run.stderr
        value = json.loads(run.stdout)
        assert value['protocolVersion'] == 1 and value['success'] == (code == 0)
        return value

    def combined(path, *options, code=0, compact=False):
        if not compact and '--full' not in options:
            options = (*options, '--full')
        run = subprocess.run([str(binary), '--json', 'narrative', 'validate',
                              str(path), '--readiness', *options],
                             cwd=root, env=env, capture_output=True, encoding='utf-8')
        assert run.returncode == code, (run.returncode, run.stdout, run.stderr)
        assert not run.stderr, run.stderr
        return json.loads(run.stdout)

    # Opt-in combined validation must be semantically identical to the
    # standalone results without re-reading and analyzing a second catalog.
    for stage, view in [('review', 'design'), ('interactive', 'approved')]:
        consolidated = combined(story, '--stage', stage, '--view', view)
        separate = readiness(story, '--stage', stage, '--view', view)
        assert consolidated['catalog'] == report['catalog']
        assert consolidated['readiness'] == separate['readiness']
        assert consolidated['diagnostics'] == report['diagnostics']
    focused = combined(story, '--stage', 'composition', '--milestone',
                       'milestone.accept-investigation')
    assert focused['readiness'] == readiness(
        story, '--stage', 'composition', '--milestone',
        'milestone.accept-investigation')['readiness']
    invalid_focus = combined(story, '--milestone', 'event.question-ivo', code=1)
    assert any(d['code'] == 'invalid-milestone-id' for d in invalid_focus['diagnostics'])
    invalid_detail = combined(story, '--milestone', 'event.question-ivo', '--detail',
                              'obligations', code=1, compact=True)
    assert invalid_detail['detail']['selection']['status'] == 'unavailable'
    assert [d for d in invalid_detail['diagnostics'] if d['code'] != 'invalid-detail-selection'] == invalid_focus['diagnostics']
    for flags in (('--detail', 'outstanding', '--milestone', 'milestone.accept-investigation'),
                  ('--detail', 'obligations', '--milestone', 'milestone.accept-investigation',
                   '--milestone', 'milestone.fleet-warned'),
                  ('--detail', 'event', '--id', event)):
        readiness(story, *flags, code=2, compact=True)
        combined(story, *flags, code=2, compact=True)
    for options in [('--stage', 'review'), ('--view', 'design'),
                    ('--readiness', '--readiness'),
                    ('--readiness', '--stage', 'unknown'),
                    ('--readiness', '--milestone')]:
        run = subprocess.run([str(binary), '--json', 'narrative', 'validate',
                              str(story), *options], cwd=root, env=env,
                             capture_output=True, encoding='utf-8')
        assert run.returncode == 2, (options, run.stdout, run.stderr)
        assert json.loads(run.stdout)['diagnostics'][0]['code'] == 'CLI_USAGE'
    print('Combined native validation/readiness matches independent reports and rejects malformed options.')

    coverage = report['catalog']['coverage']
    position_ids = ('narrative-position.horn-ending', 'narrative-position.after-question')
    compact_coverage = validate(story, compact=True)['summary']['coverage']
    assert 'positions' not in compact_coverage
    assert 'positions' in validate(story, 0, '--position', position_ids[0])['summary']['coverage']
    for flags in (('--summary',), ('--full', '--full')):
        assert validate(story, 2, *flags)['diagnostics'][0]['code'] == 'CLI_USAGE'
        assert readiness(story, *flags, code=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    for requested in (position_ids[:1], position_ids):
        selectors = [part for id in requested for part in ('--position', id)]
        scoped = validate(story, 0, *selectors)
        assert 'catalog' not in scoped
        expected = []
        for id in requested:
            row = next(p for p in coverage['narrativeState'] if p['id'] == id)
            expected.append({key: row[key] for key in ('id', 'status', 'state')})
        assert scoped['summary']['coverage'] == dict(compact_coverage, positions=expected)
    for invalid in ('narrative-position.missing', 'event.question-ivo', 'not an ID'):
        scoped = validate(story, 1, '--position', invalid, '--position', position_ids[0])
        assert scoped['diagnostics'][0]['code'] == 'invalid-position-id'
        assert [p['id'] for p in scoped['summary']['coverage']['positions']] == [position_ids[0]]
    for options in (('--full', '--position', position_ids[0]), ('--position',),
                    ('--position', position_ids[0], '--position', position_ids[0])):
        assert validate(story, 2, *options)['diagnostics'][0]['code'] == 'CLI_USAGE'
    for command, expected in (('validate', '--position'), ('metrics', 'word counts')):
        help_text = subprocess.check_output([str(binary), 'narrative', command, '--help'],
                                            cwd=root, env=env, encoding='utf-8')
        assert expected in help_text

    # Private idea files are not canonical Story records, even when they use
    # the Markdown extension and contain invalid Story frontmatter.
    task = ('--kind', 'event', '--id', 'event.question-ivo', '--scope', 'related')
    original_reports = (validate(), readiness(story, '--stage', 'composition'),
                        context(story, *task))
    private = story / '.story-inbox' / 'ideas'
    (private / 'nested').mkdir(parents=True)
    (private / 'private.yaml').write_text('private: author-only idea\n')
    (private / 'private.md').write_text('private author-only Markdown, not Story frontmatter\n')
    (private / 'nested' / 'draft.md').write_text('nested confidential draft\n')
    private_reports = (validate(), readiness(story, '--stage', 'composition'),
                       context(story, *task))
    assert private_reports == original_reports
    assert context(story, '--kind', 'review')['manifest'] == review
    assert all('.story-inbox' not in json.dumps(report) for report in private_reports)

    # The exclusion must not silence malformed Markdown in canonical folders.
    malformed = story / 'events' / 'malformed.md'
    malformed.write_text('Not a canonical Story record\n')
    for report in (validate(story, 1), readiness(story, code=1),
                   context(story, *task, code=1)):
        assert any(d['code'] == 'frontmatter' and d['path'] == 'events/malformed.md'
                   for d in report['diagnostics']), report['diagnostics']
    malformed.unlink()

    expectations = [
        ('01-foundation', ('passed', 'needs-work', 'needs-work', 'needs-work', 'needs-work')),
        ('02-architecture', ('passed', 'passed', 'needs-work', 'needs-work', 'needs-work')),
        ('03-events', ('passed', 'passed', 'passed', 'needs-work', 'needs-work')),
        ('04-composition', ('passed', 'passed', 'passed', 'passed', 'unverified')),
    ]
    stages = ('foundation', 'architecture', 'interactive', 'composition', 'review')
    for fixture, expected in expectations:
        path = source / 'tests/fixtures/narrative/planning-stages' / fixture
        value = readiness(path)['readiness']
        actual = tuple(value['design']['stages'][stage]['minimum']
                       for stage in stages)
        assert actual == expected, (fixture, actual, expected)
        assert value['enrichmentAllowed'] is True
        assert value['qualitative']['status'] == 'not-assessed'
        for stage in stages:
            gate = value['design']['stages'][stage]
            assert all(f['requirementId'] and f['code'] and f['status'] in ('satisfied', 'missing',
                'blocked', 'unverified') for f in gate['findings'])
            assert all('path' in f and 'line' in f and 'column' in f
                       for f in gate['findings'])

    # Phase 0 handoff: two composed Milestones, two deliberately unfinished ones.
    # Grow the same Story with independent planning records (no extra solver branches).
    planning = source / 'tests/fixtures/narrative/planning-stages'
    scaled = root / 'summary-story'
    shutil.copytree(planning / '04-composition', scaled)
    finished = (scaled / 'milestones/warning.md').read_text()
    partial_plan = (planning / '02-architecture/milestones/warning.md').read_text()
    def add_milestone(name, template):
        (scaled / f'milestones/{name}.md').write_text(template.replace(
            'id: milestone.warning', f'id: milestone.{name}'))
    add_milestone('second', finished)
    add_milestone('later', partial_plan)
    add_milestone('last', partial_plan)
    selectors = ('--stage', 'composition', '--view', 'design', '--milestone', 'milestone.warning',
                 '--milestone', 'milestone.second')
    argv = [str(binary), '--no-daemon', '--json', 'narrative', 'validate', str(scaled),
            '--readiness', *selectors]
    focused_sizes = []
    for extra in (0, 128):
        for i in range(extra):
            add_milestone(f'future-{i:03}', partial_plan)
        full_bytes = subprocess.check_output([*argv, '--full'], env=env)
        compact_bytes = subprocess.check_output(argv, env=env)
        assert json.loads(subprocess.check_output([binary, '--json', 'narrative', 'readiness', scaled, *selectors], env=env))['summary']['readiness'] == json.loads(compact_bytes)['summary']['readiness']
        print(f'{8 + extra} records: full {len(full_bytes)}, summary {len(compact_bytes)} bytes')
        assert len(compact_bytes) < len(full_bytes) / 3 and len(compact_bytes) < 16000
        compact = json.loads(compact_bytes)
        assert compact['exitCode'] == 0 and compact['success'] and compact['protocolVersion'] == 1
        summary = compact['summary']
        assert summary['recordCount'] == 8 + extra and '--detail' in summary['fullDetail'] and '--full' not in summary['fullDetail']
        assert summary['coverage']['statusCounts']['eventProgress'] == {'reachable': 1}
        assert summary['coverage']['search'] == {'limit': 4096, 'truncated': False}
        assert summary['coverage']['unverified']
        gates = summary['readiness']
        # A fixed subject does not bring unrelated future Milestone obligations into context.
        focused_args = ('--stage', 'composition', '--view', 'design', '--detail', 'obligations',
                        '--id', 'milestone.later')
        focused_argv = [binary, '--json', 'narrative', 'validate', scaled, '--readiness', *focused_args]
        focused_bytes = subprocess.check_output(focused_argv, env=env)
        focused_sizes.append(len(focused_bytes))
        focused = json.loads(focused_bytes)['detail']
        full_readiness = json.loads(full_bytes)['readiness']
        assert focused['items'] == [r for r in full_readiness['focus']['blockingGaps']
                                   if r['subjectId'] == 'milestone.later']
        assert focused['wholeStoryMinimum'] == full_readiness['focus']['minimum']
        assert focused['selection']['truncated'] is False
        standalone = readiness(scaled, *focused_args, compact=True)['detail']
        assert standalone['items'] == focused['items']
        outstanding = readiness(scaled, '--detail', 'outstanding', '--id', 'milestone.later',
                                compact=True)['detail']
        assert outstanding['items'] == [r for r in full_readiness['outstanding']
                                       if r['id'] == 'milestone.later']
        cluster = readiness(scaled, '--stage', 'composition', '--milestone', 'milestone.warning',
                            '--detail', 'obligations', compact=True)['detail']
        assert cluster['items'] == full_readiness['clusters'][0]['findings']
        assert cluster['bounded'] == full_readiness['clusters'][0]['bounded']
        assert gates['wholeStoryMinima']['design']['composition'] == 'needs-work'
        assert gates['wholeStoryMinima']['approved']['foundation'] == 'needs-work'
        assert gates['wholeStoryFocus']['blockingGaps']['items'][0]['path']
        assert [c['minimum'] for c in gates['clusters']] == ['passed', 'passed']
        assert gates['outstanding']['truncated'] == bool(extra)
        assert gates == readiness(scaled, *selectors, compact=True)['summary']['readiness']
    assert focused_sizes[1] < focused_sizes[0] + 512, focused_sizes
    print('Fixed subject detail bytes:', focused_sizes)
    human = subprocess.check_output([binary, 'narrative', 'validate', scaled, '--readiness',
                                     *selectors], text=True)
    assert 'Diagnostics: 0' in human and 'whole Story: needs-work' in human
    assert 'milestone.second: passed' in human
    whole = context(scaled, '--kind', 'review')['manifest']
    assert whole['bounded']['truncated'] and len(whole['files']) == 128
    assert [f['path'] for f in whole['files']] == sorted(
        p.relative_to(scaled).as_posix() for p in scaled.rglob('*.md'))[:128]
    add_milestone('second', partial_plan)
    blocked = combined(scaled, *selectors, compact=True)['summary']['readiness']['clusters'][1]
    assert blocked['minimum'] == 'needs-work' and any(
        f['subjectId'] == 'milestone.second' for f in blocked['blockingGaps']['items'])
    (scaled / 'bad.md').write_text('not a Story record')
    invalid = combined(scaled, *selectors, compact=True, code=1)
    assert any(d['path'] == 'bad.md' and d['line'] == 1 for d in invalid['diagnostics'])
    focused_invalid = combined(scaled, '--stage', 'composition', '--detail', 'obligations',
                               compact=True, code=1)
    assert focused_invalid['diagnostics'] == invalid['diagnostics']

    # All-status structural success is not approved-canon readiness.
    full = readiness(story, '--stage', 'composition')['readiness']
    assert full['focus']['minimum'] == 'passed'
    assert full['design']['stages']['review']['minimum'] == 'unverified'
    assert full['approved']['stages']['foundation']['minimum'] == 'needs-work'
    assert full['authorization']['status'] == 'not-assessed'
    assert 'engine-playability' in full['qualitative']['unverified']
    assert full['outstanding'] == []

    # A later unfinished Milestone must not invalidate an independent
    # earlier implementation cluster. Editing its prerequisite must.
    staged = root / 'milestone-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', staged)
    new = staged / 'milestones/later-work.md'
    new.write_text("""---
schema: '0.1'
type: milestone
id: milestone.later-work
title: The future opens
status: draft
completeness: partial
decisions: []
change: A later task is still being designed.
arcs: [arc.earned-trust]
fulfillment:
  any_of: []
---
The later work is intentionally unfinished.
""")
    before = snapshot(staged)
    stage_report = readiness(staged, '--stage', 'interactive',
                             '--milestone', 'milestone.accept-investigation')['readiness']
    assert stage_report['focus']['minimum'] == 'needs-work'
    selected = stage_report['clusters'][0]
    assert selected['id'] == 'milestone.accept-investigation'
    assert selected['minimum'] == 'passed'
    assert selected['bounded']['truncated'] is False
    assert 'milestone.later-work' not in selected['recordIds']
    assert 'milestone.accept-investigation' in selected['recordIds']
    assert stage_report['outstanding'] and any(
        f['id'] == 'milestone.later-work' and f['code'] == 'supply-relationship'
        and f['requiredBy'] == 'interactive' for f in stage_report['outstanding'])
    assert snapshot(staged) == before
    assert readiness(staged, '--stage', 'interactive', '--milestone',
                     'milestone.accept-investigation')['readiness'] == stage_report

    change = staged / 'milestones/accept-investigation.md'
    original = change.read_text()
    change.write_text(original.replace(
        'fulfillment:\n  any_of:\n    - [event.inspection-permitted]\n'
        '    - [event.find-cut-strap, event.present-evidence]',
        'completeness: partial\nfulfillment:\n  any_of: []'))
    changed = readiness(staged, '--stage', 'interactive',
                        '--milestone', 'milestone.accept-investigation')['readiness']
    assert changed['clusters'][0]['minimum'] == 'needs-work'
    assert any(f['code'] == 'milestone-fulfillment' and f['status'] == 'missing'
               for f in changed['clusters'][0]['findings'])
    assert any(f['id'] == 'milestone.accept-investigation' and
               f['code'] == 'supply-relationship' for f in changed['outstanding'])

    # A composed Story can have a chain longer than six reference hops.
    deep = root / 'deep-readiness'
    shutil.copytree(planning / '04-composition', deep)
    event_template = (deep / 'events/restore-bell.md').read_text()
    content_template = (deep / 'authored-content/bell.md').read_text()
    for idx in range(1, 9):
        predecessor = 'event.restore-bell' if idx == 1 else f'event.chain-{idx - 1}'
        (deep / f'events/chain-{idx}.md').write_text(event_template.replace(
            'event.restore-bell', f'event.chain-{idx}').replace(
            'completed: []\n      not_completed:', f'completed: [{predecessor}]\n      not_completed:'))
        (deep / f'authored-content/chain-{idx}.md').write_text(content_template.replace(
            'authored-content.bell', f'authored-content.chain-{idx}').replace(
            'event.restore-bell', f'event.chain-{idx}'))
    for idx in (3, 6, 8):
        (deep / f'milestones/chain-{idx}.md').write_text(finished.replace(
            'milestone.warning', f'milestone.chain-{idx}').replace(
            'event.restore-bell', f'event.chain-{idx}'))
    (deep / 'puzzles').mkdir()
    (deep / 'puzzles/repair.md').write_text('''---
schema: '0.1'
type: puzzle
id: puzzle.repair
title: Repair the signal
status: draft
decisions: []
objective: Find and fit the replacement part.
clues: [authored-content.bell]
solutions: [event.chain-1]
---
The first repair points to the replacement part.
''')
    final_selector = ('--view', 'design', '--milestone', 'milestone.chain-8')
    for stage in ('architecture', 'interactive', 'composition'):
        report = readiness(deep, '--stage', stage, *final_selector)['readiness']
        assert report['focus']['minimum'] == 'passed', report['focus']['blockingGaps']
        late = report['clusters'][0]
        gaps = late['stages'][stage]['blockingGaps']
        assert late['minimum'] == 'passed' and not gaps, (late['minimum'], gaps[:2])
        assert late['findings'] == [] and not late['bounded']['truncated']
        assert {'event.restore-bell', 'authored-content.bell', 'puzzle.repair'} <= set(late['recordIds'])
    options = ('--stage', 'composition', *final_selector)
    compact_late = combined(deep, *options, compact=True)['summary']['readiness']['clusters'][0]
    assert compact_late['minimum'] == 'passed'
    assert compact_late['blockingGaps'] == {'total': 0, 'truncated': False, 'items': []}

    # A genuinely absent attachment remains a gap, even deep in the chain.
    missing_content = deep / 'authored-content/chain-2.md'
    content = missing_content.read_text()
    missing_content.unlink()
    late = readiness(deep, *options)['readiness']['clusters'][0]
    assert late['minimum'] == 'needs-work'
    assert any(f['code'] == 'event-authored-content' and f['status'] == 'missing'
               and f['subjectId'] == 'event.chain-2' for f in late['findings'])
    missing_content.write_text(content)

    # The record cap can still cut a real predecessor out of the display.
    for idx in range(128):
        (deep / f'authored-content/extra-{idx:03}.md').write_text(content_template.replace(
            'authored-content.bell', f'authored-content.extra-{idx:03}').replace(
            'event.restore-bell', 'event.chain-8'))
    bound = readiness(deep, *options)['readiness']['clusters'][0]
    assert bound['bounded']['truncated'] and bound['minimum'] == 'unverified'
    assert len(bound['recordIds']) == 128 and 'event.restore-bell' not in bound['recordIds']
    assert bound['findings'] == []
    assert bound['stages']['composition']['minimum'] == 'unverified'
    compact_bound = combined(deep, *options, compact=True)['summary']['readiness']['clusters'][0]
    assert compact_bound['bounded']['truncated'] and compact_bound['minimum'] == 'unverified'
    assert compact_bound['blockingGaps']['total'] == 0

    # Approved scope excludes unrelated draft/superseded records. Status is
    # not inferred from draft structural reachability.
    canon = root / 'approved-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', canon)
    direction = canon / 'creative-direction/last-bell.md'
    direction.write_text(direction.read_text().replace('status: draft', 'status: approved'))
    only = readiness(canon, '--view', 'approved', '--stage', 'foundation')['readiness']
    assert only['focus']['minimum'] == 'passed'
    assert only['approved']['stages']['architecture']['minimum'] == 'needs-work'
    approved_target = canon / 'milestones/accept-investigation.md'
    approved_target.write_text(approved_target.read_text().replace('status: draft', 'status: approved'))
    approved_cluster = readiness(canon, '--view', 'approved', '--stage', 'composition',
                                 '--milestone', 'milestone.accept-investigation')['readiness']['clusters'][0]
    assert approved_cluster['minimum'] == 'needs-work' and not approved_cluster['bounded']['truncated']
    assert any(f['code'] == 'scope-reference-missing' and f['status'] == 'blocked'
               and f['path'] == 'milestones/accept-investigation.md' for f in approved_cluster['findings'])
    bad_draft = canon / 'events/horn-warning.md'
    bad_draft.write_text(bad_draft.read_text().replace(
        'event.question-ivo', 'event.does-not-exist'))
    bad = readiness(canon, '--view', 'approved', '--stage', 'foundation', code=1)
    assert any(d['code'] == 'broken-reference' for d in bad['diagnostics'])
    assert bad['readiness']['focus']['minimum'] == 'passed'
    assert bad['readiness']['design']['stages']['architecture']['minimum'] == 'needs-work'
    assert any(f['code'] == 'broken-reference' and f['path'] == 'events/horn-warning.md'
               and f['line'] > 1 and f['column'] > 0
               for f in bad['readiness']['design']['stages']['architecture']['findings'])

    # Rejected records have no admitted status: never silently drop their errors
    # from a readiness gate (including a requested implementation cluster).
    rejected = root / 'rejected-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/04-composition', rejected)
    for document in rejected.rglob('*.md'):
        document.write_text(document.read_text().replace('status: draft', 'status: approved'))
    baseline = readiness(rejected, '--stage', 'composition')['readiness']
    assert all(baseline[view]['stages']['composition']['minimum'] == 'passed'
               for view in ['design', 'approved'])
    for text in ['not frontmatter', '---\ninvalid: [\n---\nProse',
                 "---\nschema: broken\n---\nProse"]:
        (rejected / 'broken.md').write_text(text)
        value = readiness(rejected, '--stage', 'composition', '--milestone',
                          'milestone.warning', code=1)['readiness']
        assert value['focus']['minimum'] != 'passed'
        assert value['clusters'][0]['minimum'] != 'passed'
        assert all(value[view]['stages']['foundation']['minimum'] != 'passed'
                   for view in ['design', 'approved'])
        assert any(f['path'] == 'broken.md' for f in value['focus']['blockingGaps'])

    uncertain = root / 'uncertain-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/04-composition', uncertain)
    event = uncertain / 'events/restore-bell.md'
    original = event.read_text()
    event.write_text(original.replace('not_completed: []',
        'not_completed: []\n      unverified: Access has not been verified.'))
    value = readiness(uncertain)['readiness']
    for stage, code in [('architecture', 'milestone-route'),
                        ('interactive', 'milestone-fulfillment')]:
        assert next(f for f in value['design']['stages'][stage]['findings']
                    if f['code'] == code)['status'] == 'unverified'
    event.write_text(original.replace('completeness: complete', 'completeness: partial'))
    value = readiness(uncertain)['readiness']
    assert next(f for f in value['focus']['findings']
                if f['code'] == 'milestone-fulfillment')['status'] == 'missing'

    # State producers are dependencies even without explicit completed-Event links.
    producers = root / 'state-producer-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/04-composition', producers)
    (producers / 'facts').mkdir()
    (producers / 'facts/ready.md').write_text("""---
schema: '0.1'
type: fact
id: fact.ready
title: Repair supplies
status: draft
decisions: []
initial: false
---
The repair supplies are ready.
""")
    event = producers / 'events/restore-bell.md'
    original = event.read_text()
    event.write_text(original.replace('not_completed: []',
        'not_completed: []\n      conditions:\n'
        '        - kind: truth\n          fact: fact.ready\n          value: true'))
    setter = producers / 'events/get-ready.md'
    setter.write_text(original.replace('event.restore-bell', 'event.get-ready').replace(
        'effects: []', 'effects:\n          - kind: truth\n'
        '            fact: fact.ready\n            value: true'))
    value = readiness(producers, '--milestone', 'milestone.warning')['readiness']
    assert value['focus']['minimum'] == 'passed'
    assert value['clusters'][0]['minimum'] == 'passed'
    assert 'event.get-ready' in value['clusters'][0]['recordIds']
    assert not value['clusters'][0]['bounded']['truncated']
    setter_source = setter.read_text()
    setter.write_text(setter_source.replace('value: true', 'value: false'))
    value = readiness(producers, '--milestone', 'milestone.warning', code=1)['readiness']
    assert value['clusters'][0]['minimum'] == 'needs-work'
    assert any(f['code'] == 'milestone-fulfillment' and f['status'] == 'blocked'
               for f in value['clusters'][0]['findings'])
    setter.write_text(setter_source)
    event.write_text(original.replace('conditions: []',
        'conditions:\n          - kind: truth\n            fact: fact.ready\n            value: true'))
    value = readiness(producers, '--milestone', 'milestone.warning')['readiness']
    assert value['clusters'][0]['minimum'] == 'passed'
    assert 'event.get-ready' in value['clusters'][0]['recordIds']

    # Long chains of recursively discovered state writers stay in scope.
    fact_source = (producers / 'facts/ready.md').read_text()
    for idx in range(6):
        (producers / f'facts/supply-{idx}.md').write_text(fact_source.replace(
            'fact.ready', f'fact.supply-{idx}'))
        writer = setter if idx == 0 else producers / f'events/supply-{idx - 1}.md'
        writer.write_text(writer.read_text().replace('not_completed: []',
            'not_completed: []\n      conditions:\n'
            f'        - kind: truth\n          fact: fact.supply-{idx}\n          value: true'))
        (producers / f'events/supply-{idx}.md').write_text(setter_source.replace(
            'event.get-ready', f'event.supply-{idx}').replace('fact.ready', f'fact.supply-{idx}'))
    value = readiness(producers, '--milestone', 'milestone.warning')['readiness']
    assert value['focus']['minimum'] == 'passed'
    assert not value['clusters'][0]['bounded']['truncated']
    assert value['clusters'][0]['minimum'] == 'passed'
    assert 'event.supply-5' in value['clusters'][0]['recordIds']

    # Different Puzzles may share solution Events without sharing requirement IDs.
    shared = root / 'shared-puzzle-readiness'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', shared)
    puzzle = shared / 'puzzles/tower-access.md'
    (shared / 'puzzles/second.md').write_text(puzzle.read_text().replace(
        'puzzle.tower-access', 'puzzle.second'))
    value = readiness(shared)['readiness']
    findings = value['focus']['findings']
    keys = [f['requirementId'] for f in findings]
    assert len(keys) == len(set(keys))
    for code in ['puzzle-solution', 'puzzle-clue-access']:
        assert {f['path'] for f in findings if f['code'] == code} >= {
            'puzzles/tower-access.md', 'puzzles/second.md'}
    print('Readiness regression contracts: rejected input, uncertainty, state dependencies and IDs passed.')

    missing = readiness(root / 'missing-root', code=1)
    assert any(d['code'] == 'io' for d in missing['diagnostics'])
    invalid = readiness(story, '--milestone', 'event.question-ivo', code=1)
    assert invalid['diagnostics'][0]['code'] == 'invalid-milestone-id'
    for args in [
        ('--stage', 'fiction'), ('--view', 'all'),
        ('--stage', 'interactive', '--stage', 'interactive'),
        ('--milestone', 'milestone.accept-investigation', '--milestone', 'milestone.accept-investigation'),
        ('--milestone',), ('--unknown', 'value'),
    ]:
        assert readiness(story, *args, code=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    assert readiness(story, '--project', str(root), code=2)['diagnostics'][0]['code'] == 'CLI_USAGE'
    print('Native readiness: staged minimums, status scopes, focused cluster, changed prerequisite, and errors passed.')

    # Regression coverage for indexed progression aggregation semantics:
    # definite/possible/optimistic classification, branch-specific vs step-wide
    # positions, duplicate-state branch witnesses, truncated conditional states,
    # and status-scoped readiness non-reuse with superseded records.
    agg = root / 'aggregation-semantics'
    shutil.copytree(planning / '04-composition', agg)
    (agg / 'facts').mkdir()
    for fname in ('signal', 'ambient'):
        (agg / f'facts/{fname}.md').write_text(f'''---
schema: '0.1'
type: fact
id: fact.{fname}
title: Fact {fname}
status: draft
decisions: []
initial: false
---
Declared boolean fact {fname}.
''', encoding='utf-8')
    (agg / 'events/restore-bell.md').write_text('''---
schema: '0.1'
type: event
id: event.restore-bell
title: Branching bell restoration
status: draft
decisions: []
participants: []
arcs: [arc.warning]
consequences: [The bell state branches]
after: []
prerequisites:
  any_of:
    - completed: []
      not_completed: []
steps:
  - id: decide
    branches:
      - id: quiet
        conditions: []
        effects: []
      - id: steady
        conditions: []
        effects: []
      - id: loud
        conditions: []
        effects:
          - kind: truth
            fact: fact.signal
            value: true
---
Three definite branches where quiet and steady produce identical state.
''', encoding='utf-8')
    (agg / 'narrative-positions').mkdir()
    for pid, extra_fields in [
        ('step-all', 'at: step\nstep: decide'),
        ('step-quiet', 'at: step\nstep: decide\nbranch: quiet'),
        ('step-loud', 'at: step\nstep: decide\nbranch: loud'),
        ('at-exit', 'at: exit'),
    ]:
        (agg / f'narrative-positions/{pid}.md').write_text(f'''---
schema: '0.1'
type: narrative-position
id: narrative-position.{pid}
title: Position {pid}
status: draft
decisions: []
event: event.restore-bell
{extra_fields}
---
Observation point {pid}.
''', encoding='utf-8')

    def truth_statuses(cov, pos_id):
        row = next(p for p in cov['narrativeState'] if p['id'] == pos_id)
        return row['status'], {
            (s['predicate']['fact'], s['predicate']['value']): s['status']
            for s in row['state'] if s['predicate']['kind'] == 'truth'
        }

    base_cov = validate(agg)['catalog']['coverage']
    # Duplicate-state branches quiet & steady must each preserve their own branch witness.
    by_branch = {(b['event'], b['step'], b['branch']): b for b in base_cov['branchProgress']}
    branch_detail = validate(agg, 0, '--detail', 'event', '--id', 'event.restore-bell',
                             compact=True)['detail']
    assert branch_detail['branchProgress'] == [b for b in base_cov['branchProgress']
                                               if b['event'] == 'event.restore-bell']
    assert by_branch[('event.restore-bell', 'decide', 'quiet')]['status'] == 'reachable'
    assert by_branch[('event.restore-bell', 'decide', 'steady')]['status'] == 'reachable'
    assert by_branch[('event.restore-bell', 'decide', 'quiet')]['branches'][-1] == 'event.restore-bell#decide/quiet'
    assert by_branch[('event.restore-bell', 'decide', 'steady')]['branches'][-1] == 'event.restore-bell#decide/steady'
    # Step-wide position sees both false and true for fact.signal -> conditional;
    # branch-specific positions isolate each branch's exact state.
    assert truth_statuses(base_cov, 'narrative-position.step-all') == ('reachable', {
        ('fact.signal', True): 'conditional', ('fact.signal', False): 'conditional',
        ('fact.ambient', True): 'unavailable', ('fact.ambient', False): 'guaranteed',
    })
    assert truth_statuses(base_cov, 'narrative-position.step-quiet') == ('reachable', {
        ('fact.signal', True): 'unavailable', ('fact.signal', False): 'guaranteed',
        ('fact.ambient', True): 'unavailable', ('fact.ambient', False): 'guaranteed',
    })
    assert truth_statuses(base_cov, 'narrative-position.step-loud') == ('reachable', {
        ('fact.signal', True): 'guaranteed', ('fact.signal', False): 'unavailable',
        ('fact.ambient', True): 'unavailable', ('fact.ambient', False): 'guaranteed',
    })

    # An unverified branch diverges possible from definite: fact.signal becomes
    # unverified at exit while invariant fact.ambient remains guaranteed/unavailable.
    event_file = agg / 'events/restore-bell.md'
    orig_event = event_file.read_text(encoding='utf-8')
    event_file.write_text(orig_event.replace(
        '      - id: loud\n        conditions: []\n',
        '      - id: loud\n        unverified: Depends on weather prose.\n        conditions: []\n'
    ), encoding='utf-8')
    unv_cov = validate(agg)['catalog']['coverage']
    assert truth_statuses(unv_cov, 'narrative-position.at-exit') == ('reachable', {
        ('fact.signal', True): 'unverified', ('fact.signal', False): 'unverified',
        ('fact.ambient', True): 'unavailable', ('fact.ambient', False): 'guaranteed',
    })
    assert truth_statuses(unv_cov, 'narrative-position.step-loud')[0] == 'unverified'
    assert all(v == 'unverified' for v in truth_statuses(unv_cov, 'narrative-position.step-loud')[1].values())
    event_file.write_text(orig_event, encoding='utf-8')

    # A partial predecessor injects unknown slots on optimistic paths -> all predicates unverified.
    (agg / 'events/partial-pre.md').write_text('''---
schema: '0.1'
type: event
id: event.partial-pre
title: Unfinished preparation
status: draft
completeness: partial
decisions: []
participants: []
arcs: [arc.warning]
consequences: [Unfinished prep]
after: []
prerequisites:
  any_of:
    - completed: []
      not_completed: []
steps: []
---
Partial predecessor event.
''', encoding='utf-8')
    opt_cov = validate(agg)['catalog']['coverage']
    assert truth_statuses(opt_cov, 'narrative-position.at-exit')[0] == 'reachable'
    assert all(v == 'unverified' for v in truth_statuses(opt_cov, 'narrative-position.at-exit')[1].values())
    (agg / 'events/partial-pre.md').unlink()

    # Superseded record must not leak full-catalog analysis into design readiness.
    (agg / 'events/superseded-extra.md').write_text('''---
schema: '0.1'
type: event
id: event.superseded-extra
title: Retired event
status: superseded
decisions: []
participants: []
arcs: [arc.warning]
consequences: [Retired path]
after: []
prerequisites:
  any_of:
    - completed: []
      not_completed: []
steps: []
---
Superseded event.
''', encoding='utf-8')
    sup_combined = combined(agg, '--stage', 'composition', '--view', 'design')
    sup_separate = readiness(agg, '--stage', 'composition', '--view', 'design')
    assert sup_combined['readiness'] == sup_separate['readiness']
    assert sup_combined['readiness']['design']['stages']['composition']['minimum'] == 'passed'
    (agg / 'events/superseded-extra.md').unlink()

    # Under search truncation, definite disagreement (yes && no) still classifies
    # as conditional, while invariant slots fall back to unverified.
    for idx in range(13):
        (agg / f'events/pad-{idx}.md').write_text(f'''---
schema: '0.1'
type: event
id: event.pad-{idx}
title: Independent pad {idx}
status: draft
decisions: []
participants: []
arcs: []
consequences: [Independent action]
after: []
prerequisites:
  any_of:
    - completed: []
      not_completed: []
steps: []
---
Independent event {idx}.
''', encoding='utf-8')
    trunc_cov = validate(agg)['catalog']['coverage']
    assert trunc_cov['search']['truncated'] is True
    assert truth_statuses(trunc_cov, 'narrative-position.step-all') == ('reachable', {
        ('fact.signal', True): 'conditional', ('fact.signal', False): 'conditional',
        ('fact.ambient', True): 'unverified', ('fact.ambient', False): 'unverified',
    })
    print('Indexed progression aggregation, witness ordering, truncation and scope-reuse regressions passed.')
