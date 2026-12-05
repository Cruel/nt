"""Route-aware native estimates, Story-wide footprint, and production-budget cases."""
from collections import Counter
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


def replace(path, old, new):
    original = path.read_text(encoding='utf-8')
    assert old in original, (path, old)
    path.write_text(original.replace(old, new, 1), encoding='utf-8')


def fingerprint(root):
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file() and not p.is_symlink()}


with tempfile.TemporaryDirectory(prefix='nt-narrative-routes-') as scratch:
    root = Path(scratch)
    story = root / 'story'
    shutil.copytree(source / 'tests/fixtures/narrative/reference-story', story)
    env = dict(os.environ, NOVELTEA_USER_CONFIG_ROOT=str(root / 'no-config'))

    def invoke(command='metrics', path=story, *, code=0, extra=(), compact=False):
        if command in ('metrics', 'validate', 'readiness') and not compact and '--full' not in extra:
            extra = (*extra, '--full')
        run = subprocess.run([str(binary), '--no-daemon', '--json', 'narrative', command, str(path), *extra],
                             cwd=root, env=env, capture_output=True, text=True)
        assert (run.returncode, run.stderr) == (code, ''), (
            run.returncode, run.stderr, run.stdout[:1000])
        data = json.loads(run.stdout)
        assert data['protocolVersion'] == 1 and data['exitCode'] == code
        assert data['success'] == (code == 0)
        return data

    # A small Story whose filenames and IDs deliberately disagree with chronology.
    chronological = root / 'chronological'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/02-architecture',
                    chronological)
    milestone = chronological / 'milestones/warning.md'
    milestone_template = milestone.read_text()
    milestone.unlink()
    (chronological / 'events/restore-bell.md').unlink()

    def write_record(filename, metadata):
        # JSON is also valid YAML frontmatter; no external Python YAML dependency.
        (chronological / filename).write_text(
            '---\n' + json.dumps({'schema': '0.1', 'status': 'draft', 'decisions': [],
                                  'title': filename, **metadata}) + '\n---\nStory prose.\n')

    def event(name, completed=(), *, after=(), alternatives=None, steps=(), partial=False):
        write_record(name + '.md', {
            'type': 'event', 'id': 'event.' + name, 'participants': [], 'arcs': [],
            'consequences': ['Something happens'], 'after': list(after),
            'prerequisites': {'any_of': alternatives if alternatives is not None else [
                {'completed': list(completed), 'not_completed': []}]},
            'steps': list(steps), **({'completeness': 'partial'} if partial else {}),
        })

    def bound(name, events):
        write_record('milestone-' + name + '.md', {
            'type': 'milestone', 'id': 'milestone.' + name, 'arcs': ['arc.warning'],
            'change': 'The warning progresses', 'fulfillment': {'any_of': [events]},
        })

    def prose(name, events):
        write_record('content-' + name + '.md', {
            'type': 'authored-content', 'id': 'authored-content.' + name,
            'events': events, 'revelations': [],
            **({'completeness': 'partial'} if not events else {}),
        })

    predicate = {'kind': 'truth', 'fact': 'fact.ready', 'value': True}
    write_record('fact.md', {'type': 'fact', 'id': 'fact.ready', 'initial': False})
    event('z-start', steps=[{'id': 'z-set', 'branches': [
        {'id': 'set', 'conditions': [], 'effects': [predicate]}]},
        {'id': 'a-follow', 'branches': [{'id': 'follow', 'conditions': [], 'effects': []}]}])
    event('y-parallel')
    event('x-middle', ['event.z-start'])
    event('b-state', alternatives=[{'completed': [], 'not_completed': [],
                                    'conditions': [predicate]}])
    event('a-end', alternatives=[
        {'completed': ['event.x-middle', 'event.b-state'], 'not_completed': []},
        {'completed': ['event.y-parallel'], 'not_completed': [],
         'conditions': [predicate]},
    ], after=['event.x-middle', 'event.b-state'])
    bound('z-opening', ['event.z-start', 'event.y-parallel'])
    bound('a-ending', ['event.a-end'])
    prose('z-opening', ['event.z-start', 'event.x-middle'])
    prose('y-parallel', ['event.y-parallel'])
    prose('a-ending', ['event.a-end'])
    prose('b-middle', ['event.x-middle', 'event.b-state'])

    def chronology():
        return [(r['id'], r['chronologyLayer']) for r in
                invoke('validate', chronological)['catalog']['coverage']['eventProgress']]

    def ordered_layers(rows):
        return [(r['id'], r['chronologyLayer']) for r in rows]

    assert chronology() == [('event.y-parallel', 0), ('event.z-start', 0),
                            ('event.b-state', 1), ('event.x-middle', 1), ('event.a-end', 2)], chronology()
    chronological_metrics = invoke(path=chronological)['metrics']
    assert ordered_layers(chronological_metrics['milestones']) == [
        ('milestone.z-opening', 0), ('milestone.a-ending', 2)]
    assert ordered_layers(chronological_metrics['contentFootprint']['authoredContent']) == [
        ('authored-content.y-parallel', 0), ('authored-content.z-opening', 0),
        ('authored-content.b-middle', 1), ('authored-content.a-ending', 2)]
    assert chronological_metrics['routes']
    for route in chronological_metrics['routes']:
        completed = route['completedEvents']
        ending = completed.index('event.a-end')
        assert completed.index('event.z-start') < ending
        assert all(completed.index(e) < ending for e in ('event.x-middle', 'event.b-state')
                   if e in completed)
        assert ('event.y-parallel' in completed[:ending] or
                {'event.x-middle', 'event.b-state'} <= set(completed[:ending]))
        assert route['chosenBranches'] == ['event.z-start#z-set/set', 'event.z-start#a-follow/follow']
        assert [m['milestoneId'] for m in route['milestones']] == [
            'milestone.z-opening', 'milestone.a-ending']
        content = chronological_metrics['contentFootprint']['authoredContent']
        expected_content = sorted(
            (r for r in content if set(r['events']) & set(completed)),
            key=lambda r: (min(completed.index(e) for e in r['events'] if e in completed), r['id']))
        assert route['authoredContentIds'] == [r['id'] for r in expected_content]
    # Reordering discovery changes the representative concurrent witness, not its ID.
    (chronological / 'z-start.md').rename(chronological / '00-start.md')
    reordered = invoke(path=chronological)['metrics']
    assert {r['id'] for r in reordered['routes']} == {r['id'] for r in chronological_metrics['routes']}
    assert {r['id']: r['completedEvents'] for r in reordered['routes']} != {
        r['id']: r['completedEvents'] for r in chronological_metrics['routes']}
    assert chronology() == [('event.y-parallel', 0), ('event.z-start', 0),
                            ('event.b-state', 1), ('event.x-middle', 1), ('event.a-end', 2)], chronology()
    # Planning remains useful without any complete Milestone-route witness.
    milestone.write_text(milestone_template.replace('milestone.warning', 'milestone.aa-unbound'))
    prose('aa-unassigned', [])
    event('c-partial', ['event.a-end'], partial=True,
          steps=[{'id': 'unfinished', 'branches': []}])
    write_record('future-fact.md', {'type': 'fact', 'id': 'fact.future', 'initial': False})
    event('d-optimistic', alternatives=[{'completed': [], 'not_completed': [],
                                         'conditions': [{**predicate, 'fact': 'fact.future'}]}])
    write_record('milestone-span.md', {
        'type': 'milestone', 'id': 'milestone.a-span', 'arcs': ['arc.warning'],
        'change': 'The warning progresses across Events',
        'fulfillment': {'any_of': [['event.a-end'], ['event.z-start', 'event.x-middle']]},
    })
    draft = invoke(path=chronological)['metrics']
    assert not draft['routes']
    assert ordered_layers(draft['milestones']) == [
        ('milestone.z-opening', 0), ('milestone.a-span', 0),
        ('milestone.a-ending', 2), ('milestone.aa-unbound', None)]
    assert draft['contentFootprint']['authoredContent'][-1]['chronologyLayer'] is None
    assert dict(chronology())['event.c-partial'] == 3
    assert dict(chronology())['event.d-optimistic'] == 4
    compact_draft = invoke(path=chronological, compact=True)['metrics']
    for field in ('milestones', 'contentFootprint'):
        assert compact_draft[field] == draft[field]
    event('a-end', after=['event.a-end'])
    invalid = invoke('validate', chronological, code=1)['catalog']
    assert any(d['code'] == 'chronology-cycle' for d in invalid['diagnostics'])
    assert all(r['chronologyLayer'] is None for r in invalid['coverage']['eventProgress'])
    assert 'milestones' not in invoke(path=chronological, code=1)['metrics']

    # Typed state gates inherit the chronological layer of their actual producer,
    # including optional "after" edges that need not occur in a given witness.
    chronological = root / 'state-chronology'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/02-architecture',
                    chronological)
    (chronological / 'events/restore-bell.md').unlink()
    write_record('fact.md', {'type': 'fact', 'id': 'fact.ready', 'initial': False})
    event('z-base')
    event('w-other')
    event('y-middle', ['event.z-base'])
    event('x-writer', after=['event.y-middle'], steps=[
        {'id': 'write', 'branches': [{'id': 'set', 'conditions': [], 'effects': [predicate]}]}])
    event('a-gated', alternatives=[
        {'completed': [], 'not_completed': [], 'conditions': [predicate]}])
    # The first alternative admits entry but cannot complete the conditioned
    # branch. The second is the only successful alternative.
    event('b-dead-end', alternatives=[
        {'completed': [], 'not_completed': ['event.x-writer']},
        {'completed': ['event.x-writer'], 'not_completed': []},
    ], steps=[{'id': 'finish', 'branches': [
        {'id': 'ready', 'conditions': [predicate], 'effects': []}]}])
    # An initially true condition must not turn two concurrent prerequisites
    # into a fictitious sequential chain.
    event('c-concurrent', alternatives=[
        {'completed': ['event.z-base', 'event.w-other'], 'not_completed': [],
         'conditions': [{**predicate, 'value': False}]}])
    event('d-disjunction', alternatives=[
        {'completed': ['event.d-disjunction'], 'not_completed': []},
        {'completed': ['event.z-base'], 'not_completed': []},
    ])
    assert chronology() == [
        ('event.w-other', 0), ('event.z-base', 0),
        ('event.c-concurrent', 1), ('event.d-disjunction', 1), ('event.y-middle', 1),
        ('event.x-writer', 2), ('event.a-gated', 3), ('event.b-dead-end', 3),
    ], chronology()

    # Bounded exploration must not erase a declared static outline. A typed
    # gate with no observed state witness remains unplaced instead.
    chronological = root / 'bounded-chronology'
    shutil.copytree(source / 'tests/fixtures/narrative/planning-stages/02-architecture',
                    chronological)
    (chronological / 'events/restore-bell.md').unlink()
    leads = [f'lead-{i:02}' for i in range(13)]
    for lead in leads:
        event(lead)
    event('z-tail', ['event.' + lead for lead in leads])
    write_record('fact.md', {'type': 'fact', 'id': 'fact.ready', 'initial': False})
    event('zz-gated', alternatives=[{'completed': ['event.z-tail'], 'not_completed': [],
                                     'conditions': [predicate]}])
    bound('bounded', ['event.lead-00', 'event.zz-gated'])
    limited = invoke('validate', chronological)['catalog']['coverage']
    assert limited['search']['truncated']
    assert dict(ordered_layers(limited['eventProgress']))['event.z-tail'] == 1
    assert dict(ordered_layers(limited['eventProgress']))['event.zz-gated'] is None
    limited_metrics = invoke(path=chronological)['metrics']
    assert ordered_layers(limited_metrics['milestones']) == [
        ('milestone.bounded', 0), ('milestone.warning', None)]

    # Two reachable endings arise from typed Choice/Relationship consequences.
    # Both use the same harbor illustration, but have separate ending prose.
    direction = story / 'creative-direction/last-bell.md'
    replace(direction, 'status: draft', 'status: approved')
    replace(direction, 'main_arc: arc.stolen-warning\n', '''main_arc: arc.stolen-warning
planning:
  choice_frequency: frequent
  choice_impact: lasting
  branching: {depth: deep, route_exclusivity: substantial}
  first_playthrough: {min_minutes: 110, max_minutes: 130}
  production:
    illustrated_backgrounds: {count: {max: 1}, firmness: soft}
    background_variants: {count: {max: 2}, firmness: hard}
    character_artwork:
      main: {count: {max: 1}, firmness: hard}
      supporting: {count: {max: 0}, firmness: soft}
  illustration_concepts:
    - {id: harbor, description: Shared harbor panorama reused on both routes,
       variants: [{id: afternoon, description: Day lighting},
                  {id: twilight, description: Evening lighting}]}
    - {id: tower, description: Unique illustration concept for the tower}
''')
    first = story / 'milestones/accept-investigation.md'
    replace(first, '    - [event.find-cut-strap, event.present-evidence]\n', '')
    replace(first, '\n---\n#', '''
duration_minutes:
  narrative: {min_minutes: 10, max_minutes: 12}
  exploration: {min_minutes: 3, max_minutes: 5}
---
#''')
    last = story / 'milestones/fleet-warned.md'
    replace(last, '\n---\n#', '''
duration_minutes:
  narrative: {min_minutes: 100, max_minutes: 110}
  exploration: {min_minutes: 5, max_minutes: 6}
route_estimates:
  - events: [event.bell-restored]
    difference: Shared repair makes the first playthrough shorter
    duration_minutes:
      narrative: {min_minutes: 98, max_minutes: 110}
  - events: [event.horn-warning]
    difference: Solo warning adds a longer investigation and dialogue
    duration_minutes:
      narrative: {min_minutes: 200, max_minutes: 230}
      exploration: {min_minutes: 12, max_minutes: 18}
---
#''')
    for name in ('mara', 'ivo'):
        replace(story / f'characters/{name}.md', 'decisions: []\n',
                'decisions: []\nartwork_tier: main\n')
    replace(story / 'characters/nessa.md', 'decisions: []\n',
            'decisions: []\nartwork_tier: supporting\n')

    for ending, event in [('bell', 'event.bell-restored'),
                          ('horn', 'event.horn-warning')]:
        extra_prose = '\nTwo\tmore.' if ending == 'horn' else ''
        (story / 'authored-content' / f'{ending}-exclusive.md').write_text(f'''---
schema: '0.1'
type: authored-content
id: authored-content.{ending}-exclusive
title: {ending.capitalize()} route exclusive content
status: draft
decisions: []
events: [{event}]
revelations: []
---
Unique ending prose only present on the {ending} route.{extra_prose}
''', encoding='utf-8')

    # Both endings reconverge through one shared Event without erasing the
    # distinct Facts/Relationships reached by their different Choice branches.
    (story / 'events/epilogue.md').write_text('''---
schema: '0.1'
type: event
id: event.epilogue
title: Shared epilogue
status: draft
decisions: []
participants: []
arcs: []
consequences: [Both routes lead to a warning that reaches the fleet]
after: [event.bell-restored, event.horn-warning]
prerequisites:
  any_of:
    - {completed: [event.bell-restored], not_completed: []}
    - {completed: [event.horn-warning], not_completed: []}
steps: []
---
The surviving fleet reaches safe harbor regardless of who sounded the warning.
''', encoding='utf-8')
    (story / 'milestones/epilogue.md').write_text('''---
schema: '0.1'
type: milestone
id: milestone.epilogue
title: Shared epilogue
status: draft
decisions: []
change: The warning resolves into safety on both branches.
arcs: [arc.stolen-warning]
fulfillment: {any_of: [[event.epilogue]]}
duration_minutes:
  narrative: {min_minutes: 0, max_minutes: 0}
  exploration: {min_minutes: 0, max_minutes: 0}
---
Both routes close the harbor incident with the same scene; zero is explicitly estimated.
''', encoding='utf-8')
    (story / 'authored-content/epilogue.md').write_text('''---
schema: '0.1'
type: authored-content
id: authored-content.epilogue
title: Shared epilogue prose
status: draft
decisions: []
events: [event.epilogue]
revelations: []
---
One reusable ending scene after both branches converge.
''', encoding='utf-8')

    before = fingerprint(story)
    first_run = invoke()
    data = first_run['metrics']

    def json_size(response):
        return len(json.dumps(response, separators=(',', ':'), ensure_ascii=False).encode('utf-8'))

    def check_summary(full):
        response = invoke(compact=True)
        summary = response['metrics']
        assert set(response) == {'success', 'exitCode', 'diagnostics', 'metrics', 'protocolVersion'}
        assert not response['diagnostics']
        assert set(summary) == ((set(full) - {'routes', 'sourceRevisions', 'budgetFindings'})
                                | {'budgetFindingsSummary', 'fullDetail'})
        for field in set(full) & set(summary):
            assert summary[field] == full[field], field
        findings = full['budgetFindings']
        assert summary['budgetFindingsSummary'] == {
            'totalCount': len(findings),
            'bySeverity': dict(Counter(f['severity'] for f in findings)),
            'byCode': dict(Counter(f['code'] for f in findings)),
            'detailsOmitted': bool(findings),
        }
        assert '--detail' in summary['fullDetail'] and '--full' not in summary['fullDetail']
        assert invoke(compact=True) == response
        return json_size(response)

    compact_size = check_summary(data)
    full_size = json_size(first_run)
    assert compact_size < full_size / 4
    assert invoke()['metrics'] == data
    assert fingerprint(story) == before
    assert not (root / 'no-config').exists()
    assert data['metricsVersion'] == 1 and data['catalogSourceRevision']
    previous_last = last.read_text()
    replace(last, 'max_minutes: 230', 'max_minutes: 231')
    changed_estimates = invoke()['metrics']
    assert changed_estimates['catalogSourceRevision'] != data['catalogSourceRevision']
    assert {r['id'] for r in changed_estimates['routes']} == {r['id'] for r in data['routes']}
    last.write_text(previous_last)
    assert data['routeCoverage']['status'] == 'bounded-complete', data['routeCoverage']
    assert data['routeCoverage']['truncated'] is False
    assert data['routeBounds']['status'] == 'declared-exhaustive'
    routes = data['routes']
    assert routes and all(r['status'] == 'structurally-reachable' for r in routes)
    index = invoke(compact=True, extra=('--detail', 'route-index'))['detail']
    assert index['items'] == [{**{k: r[k] for k in (
        'id', 'status', 'wordCount', 'narrativeMinutes', 'explorationMinutes', 'totalMinutes')},
        'durationIssueCodes': sorted({issue['code'] for issue in r['durationIssues']})}
        for r in routes]
    assert index['routeCoverage'] == data['routeCoverage']
    branch = next(b for r in routes for b in r['chosenBranches'])
    for witness, field in (('event.bell-restored', 'completedEvents'), (branch, 'chosenBranches')):
        selected = invoke(compact=True, extra=('--detail', 'route-index', '--id', witness))['detail']
        assert [r['id'] for r in selected['items']] == [
            r['id'] for r in routes if witness in r[field]]
        assert selected['selection']['total'] == len(routes)
    absent = invoke(compact=True, code=1, extra=('--detail', 'route-index', '--id', 'event.absent'))
    assert absent['detail']['selection']['status'] == 'no-match'
    for route in routes:
        query = invoke(compact=True, extra=('--detail', 'route', '--id', route['id']))
        detail = query['detail']
        assert detail['items'] == [route]
        assert detail['catalogSourceRevision'] == data['catalogSourceRevision']
        assert detail['routeCoverage'] == data['routeCoverage']
        assert detail['selection']['truncated'] is False
        assert json_size(query) < full_size / 2
    budget_query = invoke(compact=True, extra=('--detail', 'budget', '--id', 'character-artwork-main'))
    assert budget_query['detail']['items'] == [
        f for f in data['budgetFindings'] if f['dimension'] == 'character-artwork-main']
    assert invoke(compact=True, extra=('--detail', 'budget'))['detail']['items'] == data['budgetFindings']
    missing = invoke(compact=True, code=1, extra=('--detail', 'route', '--id', 'unknown'))
    assert missing['detail']['selection']['status'] == 'no-match'
    for flags in (('--detail', 'route'), ('--detail', 'route-index', '--id', ''),
                  ('--detail', 'route-index', '--full'), ('--detail', 'invalid'),
                  ('--detail', 'budget', '--detail', 'route-index'), ('--id', 'x')):
        invoke(compact=True, code=2, extra=flags)
    assert len({r['id'] for r in routes}) == len(routes)
    assert all(len(r['milestones']) == 3 for r in routes)
    for route in routes:
        outcome = next(s['value'] for s in route['state']
                       if s['predicate'] == {'kind': 'outcome',
                                             'choice_point': 'choice-point.question-ivo'})
        assert outcome == ('ask' if 'event.bell-restored' in route['completedEvents'] else 'leave')
        branches = route['chosenBranches']
        assert branches.index(f'event.question-ivo#question/{outcome}') < branches.index(
            'event.question-ivo#answer/' + ('confession-heard' if outcome == 'ask' else 'no-answer'))
    assert all('event.epilogue' in r['completedEvents'] for r in routes)
    assert all(len(set(r['completedEvents'])) == len(r['completedEvents']) for r in routes)
    selected = lambda route, id: next(m for m in route['milestones'] if m['milestoneId'] == id)
    assert {selected(r, 'milestone.fleet-warned')['alternative'] for r in routes} == {0, 1}
    assert all(selected(r, 'milestone.accept-investigation')['alternative'] == 0
               for r in routes)
    assert any(r['totalMinutes']['min_minutes'] < 120 for r in routes)
    assert any(r['totalMinutes']['min_minutes'] > 200 for r in routes)
    assert all(r['totalMinutes']['max_minutes'] <= 265 for r in routes)
    assert any(selected(r, 'milestone.fleet-warned')['difference'] for r in routes)
    bounds = data['routeBounds']['guaranteedMinutes']
    assert bounds and bounds['min_minutes'] < 120 and bounds['max_minutes'] > 230
    assert data['stateDivergences']
    assert any(d['predicate']['kind'] == 'relationship' for d in data['stateDivergences'])

    footprint = data['contentFootprint']
    assert footprint['distinctAuthoredContentCount'] == 6
    assert {row['id']: row['wordCount'] for row in footprint['authoredContent']} == {
        'authored-content.quay': 224, 'authored-content.tower': 219,
        'authored-content.well': 225, 'authored-content.epilogue': 8,
        'authored-content.bell-exclusive': 9, 'authored-content.horn-exclusive': 11,
    }
    assert footprint['totalWordCount'] == 696
    assert footprint['sharedWordCount'] == 676
    assert footprint['routeExclusiveWordCount'] == 20
    assert data['routeBounds']['observedWordCount'] == {'min': 685, 'max': 687}
    for route in routes:
        assert route['wordCount'] == (685 if 'event.bell-restored' in route['completedEvents']
                                      else 687)
    assert footprint['illustrationConceptCount'] == 2
    assert footprint['illustrationVariantCount'] == 2
    assert footprint['routeIllustrationAssignment'] == 'unverified'
    assert set(footprint['routeExclusiveContentIds']) == {
        'authored-content.bell-exclusive', 'authored-content.horn-exclusive'}
    assert {'authored-content.quay', 'authored-content.tower', 'authored-content.well',
            'authored-content.epilogue'} <= (
        set(footprint['sharedContentIds']))
    assert all(len(set(r['authoredContentIds'])) == len(r['authoredContentIds']) for r in routes)
    assert all(len(r['authoredContentIds']) < footprint['distinctAuthoredContentCount']
               for r in routes)
    # Choice frequency and number of engine Rooms are not used to count Content.
    assert footprint['characterArtworkTiers']['main']['count'] == 2
    assert footprint['characterArtworkTiers']['supporting']['count'] == 1

    budget = data['budgetFindings']
    by_dimension = {}
    for finding in budget:
        by_dimension.setdefault(finding['dimension'], []).append(finding)
    assert by_dimension['illustrated-backgrounds'][0]['status'] == 'soft-overage'
    assert by_dimension['illustrated-backgrounds'][0]['severity'] == 'warning'
    assert by_dimension['background-variants'][0]['status'] == 'within-budget'
    assert by_dimension['character-artwork-main'][0]['status'] == 'hard-violation'
    assert by_dimension['character-artwork-main'][0]['severity'] == 'error'
    assert by_dimension['character-artwork-supporting'][0]['status'] == 'soft-overage'
    # Code dispatch must compare the text, not string-literal pointer identity.
    # Clang rejects pointer-to-literal comparisons and MSVC/GCC may silently
    # produce the wrong semantic code if two literals have different addresses.
    assert by_dimension['illustrated-backgrounds'][0]['code'] == 'budget-soft-overage'
    assert by_dimension['background-variants'][0]['code'] == 'budget-within-target'
    assert by_dimension['character-artwork-main'][0]['code'] == 'budget-hard-violation'
    assert {'target-risk', 'target-overrun'} <= {
        d['status'] for d in by_dimension['first-playthrough']}, by_dimension['first-playthrough']

    # Missing estimates never become zero; a bounded catalog still lists routes
    # and witnessed Content, but cannot claim complete playtime bounds.
    previous = last.read_text()
    replace(last, '      exploration: {min_minutes: 12, max_minutes: 18}\n', '')
    replace(last, '  exploration: {min_minutes: 5, max_minutes: 6}\n', '')
    partial = invoke()['metrics']
    assert any(r['totalMinutes'] is None for r in partial['routes'])
    assert partial['routeBounds']['guaranteedMinutes'] is None
    assert any(d['status'] == 'unverified' for d in partial['budgetFindings']
               if d['dimension'] == 'first-playthrough')
    last.write_text(previous)

    # Impossible typed references fail closed, rather than inventing routes.
    previous = last.read_text()
    replace(last, 'events: [event.bell-restored]', 'events: [event.not-real]')
    invalid = invoke(code=1)
    assert 'routes' not in invalid['metrics']
    assert any(d['code'] == 'schema' for d in invalid['diagnostics'])
    last.write_text(previous)

    # A contradictory/nonexclusive selection cannot silently choose one route.
    previous = first.read_text()
    replace(first, '    - [event.inspection-permitted]\n',
            '    - [event.inspection-permitted]\n'
            '    - [event.find-cut-strap, event.present-evidence]\n')
    ambiguous = invoke()['metrics']
    assert ambiguous['routeCoverage']['status'] == 'unverified'
    assert ambiguous['routeCoverage']['unsupportedHistories'] > 0
    assert ambiguous['routeBounds']['guaranteedMinutes'] is None
    first.write_text(previous)

    for args in [('not-an-option',), ('--base', 'HEAD')]:
        assert invoke(code=2, extra=args)['diagnostics'][0]['code'] == 'CLI_USAGE'

    assert invoke()['metrics'] == data
    assert fingerprint(story) == before

    # Identical fulfillment selectors are one shared time segment; a different
    # selector overlapping the same Event cannot be safely apportioned.
    epilogue = story / 'milestones/epilogue.md'
    original_epilogue = epilogue.read_text()
    replace(epilogue, 'narrative: {min_minutes: 0, max_minutes: 0}',
            'narrative: {min_minutes: 3, max_minutes: 3}')
    duplicate = story / 'milestones/revisit.md'
    duplicate.write_text('''---
schema: '0.1'
type: milestone
id: milestone.revisit
title: The same shared scene, referenced twice
status: draft
decisions: []
change: This milestone reuses the epilogue as a fulfillment witness.
arcs: [arc.stolen-warning]
fulfillment: {any_of: [[event.epilogue]]}
duration_minutes:
  narrative: {min_minutes: 3, max_minutes: 3}
  exploration: {min_minutes: 0, max_minutes: 0}
---
The shared event is one physical story segment, not two separate scenes.
''', encoding='utf-8')
    deduplicated = invoke()['metrics']
    assert any(m['accounting'] == 'shared-deduplicated'
               for route in deduplicated['routes'] for m in route['milestones'])
    mins = lambda result: sorted({r['totalMinutes']['min_minutes'] for r in result['routes']})
    assert mins(deduplicated) == [x + 3 for x in mins(data)]
    previous_last = last.read_text()
    replace(last, '    - [event.horn-warning]\n', '')
    replace(last, '''  - events: [event.horn-warning]
    difference: Solo warning adds a longer investigation and dialogue
    duration_minutes:
      narrative: {min_minutes: 200, max_minutes: 230}
      exploration: {min_minutes: 12, max_minutes: 18}
''', '')
    linear = invoke()['metrics']
    assert linear['route']['status'] == 'provisional-single-alternative'
    assert linear['route']['totalMinutes'] == {'min_minutes': 119.0,
                                               'max_minutes': 136.0}
    assert linear['coverage']['routeTotalAvailable'] is True

    # Unrelated incompleteness must not restore the previously double-counted
    # milestone sum. Supported histories still deduplicate the shared epilogue,
    # but incomplete search is not proof of a unique Story-wide route total.
    epilogue_event = story / 'events/epilogue.md'
    original_event = epilogue_event.read_text()
    replace(epilogue_event, 'status: draft\n', 'status: draft\ncompleteness: partial\n')
    incomplete = invoke()['metrics']
    assert incomplete['routeCoverage']['status'] == 'unverified'
    assert incomplete['routes'] and any(r['totalMinutes'] is not None
                                         for r in incomplete['routes'])
    assert incomplete['contentFootprint']['totalWordCount'] == 696
    assert incomplete['contentFootprint']['sharedWordCount'] is None
    assert incomplete['contentFootprint']['routeExclusiveWordCount'] is None
    assert incomplete['routeBounds']['observedWordCount'] == {'min': 685, 'max': 685}
    assert incomplete['route']['totalMinutes'] is None
    assert incomplete['coverage']['routeTotalAvailable'] is False
    epilogue_event.write_text(original_event)

    # Partially shared Event selectors cannot be apportioned and must not
    # leave a stale 'routeTotalAvailable' flag from the original naive sum.
    replace(duplicate, '[[event.epilogue]]',
            '[[event.epilogue, event.inspection-permitted]]')
    overlapping = invoke()['metrics']
    assert any(m['accounting'] == 'unverified-overlap'
               for route in overlapping['routes'] for m in route['milestones'])
    assert all(r['totalMinutes'] is None for r in overlapping['routes'])
    assert overlapping['routeBounds']['guaranteedMinutes'] is None
    issues = overlapping['routeBounds']['durationIssues']
    assert issues['byCode']['overlapping-milestone-events'] >= 1
    assert any('event.inspection-permitted' in i['eventIds']
               and i['otherMilestoneIds']
               for i in issues['sample'] if i['code'] == 'overlapping-milestone-events')
    overlap_index = invoke(compact=True, extra=('--detail', 'route-index'))['detail']
    assert all('overlapping-milestone-events' in r['durationIssueCodes']
               for r in overlap_index['items'])
    assert overlap_index['routeBounds'] == overlapping['routeBounds']
    assert overlapping['route']['totalMinutes'] is None
    assert overlapping['coverage']['routeTotalAvailable'] is False
    last.write_text(previous_last)
    duplicate.unlink()
    epilogue.write_text(original_epilogue)
    assert invoke()['metrics'] == data

    # An independent Event explosion exceeds the bounded solver. Its sampled
    # histories remain evidence, not exhaustive timing or exclusivity claims.
    for index in range(13):
        (story / 'events' / f'independent-{index}.md').write_text(f'''---
schema: '0.1'
type: event
id: event.independent-{index}
title: Optional independent event {index}
status: draft
decisions: []
participants: []
arcs: []
consequences: [Optional independent discovery]
after: []
prerequisites:
  any_of:
    - {{completed: [], not_completed: []}}
steps: []
---
The player may witness optional discovery {index}.
''', encoding='utf-8')
        if index == 1:
            expanded_response = invoke()
            expanded = expanded_response['metrics']
            expanded_size = check_summary(expanded)
            print('Route counts and JSON bytes:', len(routes), len(expanded['routes']),
                  full_size, compact_size, json_size(expanded_response), expanded_size)
            assert len(expanded['routes']) > len(routes)
            assert json_size(expanded_response) > 64 * 1024
            assert expanded_size < 64 * 1024
            assert expanded_size < compact_size * 2
            route = expanded['routes'][0]
            focused = invoke(compact=True, extra=('--detail', 'route', '--id', route['id']))
            assert focused['detail']['items'] == [route]
            assert json_size(focused) < json_size(expanded_response) / 4
    crowded = invoke()['metrics']
    check_summary(crowded)
    assert crowded['routeCoverage']['status'] == 'unverified', crowded['routeCoverage']
    assert crowded['routeCoverage']['truncated'] is True
    crowded_index = invoke(compact=True, extra=('--detail', 'route-index'))['detail']
    assert crowded_index['routeCoverage'] == crowded['routeCoverage']
    assert crowded_index['routeBounds'] == crowded['routeBounds']
    assert [r['id'] for r in crowded_index['items']] == [r['id'] for r in crowded['routes']]
    assert crowded_index['selection']['truncated'] is False  # display vs solver bounds
    missing = invoke(compact=True, code=1, extra=('--detail', 'route', '--id', 'unwitnessed'))
    assert missing['detail']['routeCoverage']['truncated'] is True
    assert missing['detail']['selection']['status'] == 'no-match'
    assert crowded['routeBounds']['guaranteedMinutes'] is None
    assert crowded['contentFootprint']['classificationCoverage'] == 'unverified'
    assert all(d['status'] == 'unverified' for d in crowded['budgetFindings']
               if d['dimension'] == 'first-playthrough')
    print('Native route-specific duration, causal state, distinct Content and budgets passed.')
