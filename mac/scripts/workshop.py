#!/usr/bin/env python3
"""Inspect local Victoria 3 mods or prepare an isolated playset from a text save."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re

WORKSHOP = Path.home() / 'Library/Application Support/Steam/steamapps/workshop/content/529340'
USER = Path.home() / 'Documents/Paradox Interactive/Victoria 3'
VERSION = '1.15.3'
# Exact Workshop identities for the standalone replays, not fuzzy title matches.
MODERN = {'2988303719': '0.99', '3725477773': '1.5.3'}
GROUPS = {
    'goods': ('goods', 'pop_needs', 'buy_packages', 'production_methods'),
    'ai': ('ai_strategies', 'ai_strategy_plans', 'ai_budget', 'ai_diplomatic_strategies', 'ai_goals'),
    'construction': ('buildings', 'building_groups', 'building_types'),
    'population': ('pop_types', 'cultures', 'religions', 'history/pops', 'pop_type_migration'),
    'script': ('on_actions', 'scripted_triggers', 'scripted_effects', 'journal_entries'),
}


def declared(pattern):
    pattern = pattern.strip()
    if not pattern:
        return 'unknown'
    if re.fullmatch(r'\d+(?:\.\d+){0,2}\.?\*?', pattern):
        if pattern.endswith('*'):
            prefix = pattern[:-1].rstrip('.')
            return 'match' if VERSION == prefix or VERSION.startswith(prefix + '.') else 'other'
        return 'match' if pattern == VERSION or VERSION.startswith(pattern + '.') else 'other'
    return 'unknown'


def info(path):
    raw = json.loads((path / '.metadata/metadata.json').read_text('utf-8-sig'))
    if not isinstance(raw, dict) or not isinstance(raw.get('name'), str) or not raw['name'].strip():
        raise ValueError('missing name')
    pattern = str(raw.get('supported_game_version') or '')
    deps = [str(x['id']) for x in raw.get('relationships') or []
            if isinstance(x, dict) and x.get('rel_type') == 'dependency' and x.get('id')]
    return dict(name=raw['name'], id=str(raw.get('id') or ''), version=str(raw.get('version') or ''),
                game=pattern, declared=declared(pattern), dependencies=deps)


def areas(path):
    result = [key for key, folders in GROUPS.items()
              if any((path / 'common' / f).is_dir() for f in folders)]
    for name in ('events', 'map_data', 'gui'):
        if (path / name).is_dir():
            result.append(name)
    if (path / 'common/pop_needs').is_dir():
        result.append('pop_needs')
    return result


def catalog(workshop, local=None):
    rows, errors = [], []
    for root in (workshop, local):
        if not root or not root.is_dir():
            continue
        for path in sorted(root.iterdir()):
            if not path.is_dir() or path.name.startswith('.'):
                continue
            try:
                rows.append((path, dict(info(path), areas=areas(path))))
            except (ValueError, OSError, TypeError) as exc:
                errors.append(dict(folder=path.name, error=type(exc).__name__))
    return rows, errors


def inventory(rows, errors):
    mods = [m for _, m in rows]
    ids = {m['id'] for m in mods}
    return dict(total=len(mods) + len(errors), readable=len(mods), errors=errors,
                declared=Counter(m['declared'] for m in mods),
                areas=Counter(area for m in mods for area in m['areas']),
                missing_dependencies=sorted({d for m in mods for d in m['dependencies']} - ids),
                mods=mods)


def save_mods(save):
    # Fail closed on binary metadata or syntax we don't recognise. Never infer names
    # by searching the save for substrings (e.g. "AI" in "Hardened AI").
    with save.open('rb') as f:
        header = f.readline(26)
        if not header.startswith(b'SAV0100') or len(header) < 23:
            raise ValueError('expected a plain-text save')
        size = int(header[15:23], 16)
        if not 0 < size <= 16 * 1024 * 1024:
            raise ValueError('invalid metadata size')
        meta = f.read(size).decode('utf-8-sig')
    if 'meta_data=' not in meta:
        raise ValueError('unrecognised save metadata')
    match = re.search(r'(?m)^\s*mods\s*=\s*\{([^{}]*)\}', meta)
    if not match:
        if re.search(r'\bmods\s*=', meta):
            raise ValueError('unsupported mod list')
        return []
    body = match[1]
    quoted = r'"(?:[^"\\]|\\["\\])*"'
    if re.sub(quoted, '', body).strip():
        raise ValueError('unrecognised mod names')
    return [json.loads(x) for x in re.findall(quoted, body)]


def select(rows, names):
    by_name = defaultdict(list)
    for path, mod in rows:
        by_name[mod['name']].append(path)
    if len(set(names)) != len(names):
        raise ValueError('duplicate mod names in save')
    selected = []
    for name in names:
        matches = by_name[name]
        if len(matches) != 1:
            raise ValueError(f'{name!r} has {len(matches)} matches. Need exactly one.')
        selected.append(matches[0])
    return selected


def inspect_set(paths, expected=None):
    mods = [info(p) for p in paths]
    names = [m['name'] for m in mods]
    if expected is not None and names != expected:
        raise ValueError('save and playset differ in mod names or order')
    ids = [m['id'] for m in mods if m['id']]
    if len(set(names)) != len(names) or len(set(ids)) != len(ids):
        raise ValueError('duplicate enabled name or mod ID')
    missing = sorted({x for m in mods for x in m['dependencies']} - set(ids))
    if missing:
        raise ValueError(f'missing declared dependencies: {missing}')
    owners = defaultdict(list)
    for path, mod in zip(paths, mods):
        mod['areas'] = areas(path)
        # Hash gameplay definitions, excluding assets and absolute local paths.
        h = hashlib.sha256()
        for folder in ('common', 'events', 'map_data', 'history', 'decisions', 'gui', '.metadata'):
            for file in sorted((path / folder).rglob('*')):
                if file.suffix.lower() not in ('.txt', '.gui', '.json', '.csv') or not file.is_file():
                    continue
                rel = file.relative_to(path).as_posix()
                h.update(rel.encode() + b'\0' + hashlib.sha256(file.read_bytes()).digest())
                if folder != '.metadata':
                    owners[rel].append(mod['name'])
        mod['definitions_sha256'] = h.hexdigest()
    return dict(mods=mods, shared_paths={key: value for key, value in owners.items() if len(value) > 1})


def profile(report, modern=False, decisions=False):
    """Pick experimental switches from the enabled definitions, never from a mod's title."""
    mods = report['mods']
    if modern or decisions:
        # Match the experiment exactly. In particular, never combine it with
        # the additional short-job grouping used for generic playsets.
        if (len(mods) != 1 or mods[0]['id'] not in MODERN or
                MODERN[mods[0]['id']] != mods[0]['version'] or mods[0]['declared'] != 'match'):
            raise ValueError('此专项配置适用于单独启用 Cold War Era 0.99 或 UNIPOLAR 1.5.3 的组合。')
        options = {'V3PERF_MODERN': '1', 'V3PERF_WIDE_NEEDS': '1', 'V3PERF_GRAIN': '0'}
        if decisions:
            options['V3PERF_DECISIONS'] = '1'
        if mods[0]['id'] == '2988303719':
            options['V3PERF_CWE_SAFE'] = '1'
            options['V3PERF_OFF'] = 'balance'
        return options
    if not mods or any(m['declared'] != 'match' for m in mods):
        return {}
    touched = {area for m in mods for area in m['areas']}
    options = {}
    if (not any(m['id'] in MODERN for m in mods) and
            touched & {'population', 'ai', 'goods', 'construction', 'script', 'events'}):
        options['V3PERF_GRAIN'] = '1'
    if 'pop_needs' in touched:
        options['V3PERF_WIDE_NEEDS'] = '1'
    return options


def error_lines(logs):
    if not (logs / 'error.log').exists():
        raise ValueError('error.log missing')
    files = [logs / 'error.log', *logs.glob('error.[0-9]*.log')]
    return Counter(re.sub(r'^\[\d\d:\d\d:\d\d\]', '', line) for path in files
                   for line in path.read_text('utf-8-sig', errors='replace').splitlines() if line.strip())


def loaded_names(logs):
    for path in [logs / 'debug.log', *logs.glob('debug.[0-9]*.log')]:
        if not path.is_file():
            continue
        text = path.read_text('utf-8-sig', errors='replace')
        marker = re.search(r'^Mod:[ \t]*\n((?:[^\n|]+\|[^\n]*\n)+)', text, re.M)
        if marker:
            return [line.split('|', 1)[0] for line in marker[1].splitlines()]
    raise ValueError('missing loaded mod list in debug logs')


def validate_runs(a, b):
    """Compare declared and observed playsets. Report exits separately from simulation equality."""
    manifests = []
    tick_sequences = []
    failures = []
    for label, run in zip('AB', (a, b)):
        info = json.loads((run / 'workshop.json').read_text())
        result = json.loads((run / 'result.json').read_text())
        names = [m['name'] for m in info['mods']]
        try:
            loaded = loaded_names(run / 'logs')
        except ValueError:
            if not result.get('observed_mods'):
                raise
            loaded = result['observed_mods']
        if not names or loaded != names or (result.get('observed_mods') and result['observed_mods'] != names):
            failures.append(f'{label}: actual mod names or order changed')
        if not result.get('mods_unchanged'):
            failures.append(f'{label}: definitions changed during run')
        if not result.get('seconds'):
            failures.append(f'{label}: missing timing window')
        ticks = (run / 'logs/dedicated_server.log').read_text(errors='replace')
        dates = re.findall(r'Processing Tick: ([0-9.]+)', ticks)
        tick_sequences.append(dates)
        if not dates or dates[-1] != info['until']:
            failures.append(f'{label}: did not reach target')
        if info.pop('patched'):
            log = (run / 'v3perf.log').read_text(errors='replace')
            if 'active features=' not in log or re.search(r'MISMATCH|mismatched=[1-9]', log):
                failures.append(f'{label}: patch inactive or mismatch')
        manifests.append(info)
    if tick_sequences[0] != tick_sequences[1]:
        failures.append('tick sequences differ')
    if manifests[0] != manifests[1]:
        failures.append('different definitions, load order, DLC or timing settings')
    errors = [error_lines(run / 'logs') for run in (a, b)]
    added, removed = (errors[1] - errors[0]).total(), (errors[0] - errors[1]).total()
    if added or removed:
        failures.append(f'error.log: {added} added, {removed} removed')
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--workshop', type=Path, default=WORKSHOP)
    parser.add_argument('--local', type=Path, default=USER / 'mod')
    parser.add_argument('--content', type=Path, default=USER / 'content_load.json')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--inventory', action='store_true', help='list the Workshop library without enabling it')
    mode.add_argument('--save', type=Path, help='resolve a text save using Workshop and local mods')
    parser.add_argument('--export', type=Path, help='write a NEW content file for bench.py, never overwrite')
    args = parser.parse_args()
    if args.export and not args.save:
        parser.error('--export needs --save')
    try:
        if args.inventory:
            if not args.workshop.is_dir():
                raise ValueError('Workshop directory not found')
            report = inventory(*catalog(args.workshop))
        else:
            content = json.loads(args.content.read_text('utf-8-sig'))
            if args.save:
                names = save_mods(args.save)
                rows, _ = catalog(args.workshop, args.local)
                selected = select(rows, names)
            else:
                selected = [Path(x['path']) for x in content['enabledMods']]
            report = inspect_set(selected)
            report['experimental_profile'] = profile(report)
            if args.export:
                config = dict(enabledMods=[dict(path=str(p)) for p in selected],
                              disabledDLC=content.get('disabledDLC', []), enabledUGC=[])
                with args.export.open('x', encoding='utf-8') as f:
                    json.dump(config, f, ensure_ascii=False)
        print(json.dumps(report, ensure_ascii=False, indent=2))
    except (ValueError, OSError, KeyError, TypeError) as e:
        parser.error(str(e))


if __name__ == '__main__':
    main()
