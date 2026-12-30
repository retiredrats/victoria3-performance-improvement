"""Offline Workshop fixtures. No Steam library or real saves are read."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parents[1] / 'scripts'))
import workshop as ws  # noqa: E402


class WorkshopTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def mod(self, folder, name, deps=(), version='1.15.*'):
        path = self.root / folder
        (path / '.metadata').mkdir(parents=True)
        data = dict(name=name, id=folder, supported_game_version=version,
                    relationships=[dict(rel_type='dependency', id=d) for d in deps])
        (path / '.metadata/metadata.json').write_text(json.dumps(data))
        return path

    def test_modern(self):
        extra = self.mod('other', 'X')
        for key, version in ws.MODERN.items():
            mod = self.mod(key, 'Conversion', version='1.15.*')
            (mod / 'common/pop_needs').mkdir(parents=True)
            m = ws.inspect_set([mod])
            self.assertNotIn('V3PERF_GRAIN', ws.profile(m))
            with self.assertRaises(ValueError):
                ws.profile(m, modern=True)  # wrong mod version
            m['mods'][0]['version'] = version
            expected = {'V3PERF_MODERN': '1', 'V3PERF_GRAIN': '0', 'V3PERF_WIDE_NEEDS': '1'}
            if key == '2988303719':
                expected['V3PERF_CWE_SAFE'] = '1'
                expected['V3PERF_OFF'] = 'balance'
            self.assertEqual(ws.profile(m, modern=True), expected)
            self.assertEqual(ws.profile(m, decisions=True), dict(expected, V3PERF_DECISIONS='1'))
            m['mods'].append(ws.info(extra))
            with self.assertRaises(ValueError):
                ws.profile(m, decisions=True)
            with self.assertRaises(ValueError):
                ws.profile(m, modern=True)

    def test_sample_attribution(self):
        from profile_report import decision_of
        outer = ['CPartialDailyTickCommand::InternalExecute()', 'CGameCommand::ExecuteGameCommand()']
        goal = ['CheckForWantedCommands_ReformGovernment()', 'CAIGoal::CheckForWantedCommands()']
        check = ['CQueueConstructionCommand::CheckValid()', 'CEventTickCommand::InternalExecute()']
        self.assertIsNone(decision_of(outer))
        self.assertEqual(decision_of(goal + outer), ('goal', 'ReformGovernment'))
        self.assertEqual(decision_of(check + goal + outer), ('command', 'CQueueConstructionCommand::CheckValid'))

    def test_versions(self):
        for version in ('1.15.3', '1.15*', '1.15.*', '1.*'):
            self.assertEqual(ws.declared(version), 'match')
        for version in ('1.15.1', '1.1*', '1.13.*'):
            self.assertEqual(ws.declared(version), 'other')
        self.assertEqual(ws.declared(''), 'unknown')

    def test_save_resolution(self):
        x, y = self.mod('x', 'AI'), self.mod('y', 'Large AI 模组')
        save = self.root / 'save.v3'
        meta = 'meta_data={\n mods={ "Large AI 模组" "AI" }\n}\n'.encode()
        save.write_bytes(f'SAV01001b280fd3{len(meta):08x}\n'.encode() + meta)
        names = ws.save_mods(save)
        self.assertEqual(ws.select(ws.catalog(self.root)[0], names), [y, x])
        with self.assertRaises(ValueError):
            ws.inspect_set([x, y], names)
        self.mod('z', 'AI')
        with self.assertRaises(ValueError):
            ws.select(ws.catalog(self.root)[0], names)
        save.write_bytes(b'SAV0105')
        with self.assertRaises(ValueError):
            ws.save_mods(save)

    def test_definition_changes_and_dependencies(self):
        x = self.mod('x', 'X', ['y'])
        with self.assertRaises(ValueError):
            ws.inspect_set([x])
        y = self.mod('y', 'Y')
        for m in (x, y):
            (m / 'common/pop_needs').mkdir(parents=True)
            (m / 'common/pop_needs/data.txt').write_text('a = {}')
        report = ws.inspect_set([y, x])
        self.assertEqual(report['shared_paths']['common/pop_needs/data.txt'], ['Y', 'X'])
        self.assertEqual(ws.profile(report), {'V3PERF_GRAIN': '1', 'V3PERF_WIDE_NEEDS': '1'})
        (x / 'common/pop_needs/data.txt').write_text('b = {}')
        self.assertNotEqual(report, ws.inspect_set([y, x]))
        z = self.mod('z', 'Z', version='1.10.*')
        self.assertEqual(ws.profile(ws.inspect_set([y, x, z])), {})
        (z / '.metadata/metadata.json').write_text('{')
        self.assertEqual(ws.inventory(*ws.catalog(self.root))['readable'], 2)

    def test_html_safety(self):
        from workshop_report import render
        self.mod('x', '</td><script>bad()</script>')
        html = render(ws.inventory(*ws.catalog(self.root)))
        self.assertNotIn('<script>bad()', html)
        self.assertIn('&lt;script&gt;', html)

    def test_evidence(self):
        a, b = self.root / 'a', self.root / 'b'
        for folder in (a, b):
            logs = folder / 'logs'
            logs.mkdir(parents=True)
            (logs / 'debug.log').write_text('Mod:\nX|folder\n\n')
            (logs / 'error.log').write_text('[01:02:03]example\n')
            (logs / 'dedicated_server.log').write_text('Processing Tick: 1871.1.2\n')
            (folder / 'workshop.json').write_text(json.dumps(dict(mods=[dict(name='X')], patched=folder == b, until='1871.1.2')))
            (folder / 'result.json').write_text(json.dumps(dict(mods_unchanged=True, seconds=3)))
        (b / 'v3perf.log').write_text('active features=balance')
        (b / 'logs/error.log').write_text('[02:03:04]example\n')
        self.assertEqual(ws.validate_runs(a, b), [])
        # A large mod can rotate every startup line out of the log. Only a
        # captured observation is an acceptable replacement, not the playset.
        (b / 'logs/debug.log').write_text('rotated')
        with self.assertRaises(ValueError):
            ws.validate_runs(a, b)
        (b / 'result.json').write_text(json.dumps(dict(mods_unchanged=True, seconds=3, observed_mods=['X'])))
        self.assertEqual(ws.validate_runs(a, b), [])
        (b / 'logs/debug.log').write_text('Mod:\nY|folder\n\n')
        (b / 'logs/error.log').write_text('[02:03:04]example\nnew\n')
        (b / 'v3perf.log').write_text('active features=balance\nMISMATCH')
        self.assertEqual(len(ws.validate_runs(a, b)), 3)


if __name__ == '__main__':
    unittest.main()
