"""What the save comparison ignores, and that it ignores nothing else."""
from pathlib import Path
from contextlib import redirect_stdout
import io
from unittest.mock import patch
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parents[1] / 'scripts'))
import compare_runs  # noqa: E402

SAVE = (b'SAV01001b280fd300000d5d\n\tpacked_date_time=16634580623427562\n treasury=1\n'
        b' x="tooltip:dw_113732628,gHL7+7cCAAA=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,Ship"\n'
        b' y="tooltip:dw_1,lQAAAA==,DATA_MILITARY_FORMATION,Formation"\n')


def content(data, chunk):
    compare_runs.CHUNK = chunk
    with tempfile.NamedTemporaryFile() as f:
        f.write(data)
        f.flush()
        with compare_runs.without_clock(Path(f.name)) as save:
            return b''.join(iter(lambda: save.read(7), b''))


def same(old, new, chunk):
    assert SAVE.count(old) == 1
    return content(SAVE.replace(old, new), chunk) == content(SAVE, chunk)


for chunk in (24, 80, 1 << 20):  # tooltips on both sides of a block boundary
    for old, new in ((b'1b280fd3', b'00000000'), (b'16634580623427562', b'16635680135055338'),
                     (b'dw_113732628', b'dw_99'), (b'gHL7+7cC', b'gHL/qQ8C')):
        # The head of a real save is far smaller than one block.
        assert chunk < 80 or same(old, new, chunk), old
    for old, new in ((b'treasury=1', b'treasury=2'), (b'lQAAAA', b'lgAAAA'), (b'Ship', b'Army'),
                     (b'MILITARY_FORMATION', b'MILITARY_UNIT')):
        assert not same(old, new, chunk), old

def world(portraits, command=10, modifiers=5, name=b'Ann'):
    text = b'SAV01001b280fd300000d5d\ncounters={\ncommand=%d\nfully_executed_commands=%d\n' % (command, command)
    text += b'fully_executed_non_ai_commands=%d\nmodifiers=%d\nnum=3\n}\nx={\n' % (command - 6, modifiers)
    for i in range(4):
        text += b'%d={\n\tloyalty=1\n' % i
        text += b'\tdna="%s"\n\n' % portraits[i] if i in portraits else b''
        text += b'\tname="%s"\n}\n' % name
    return text + b'}\n'


def portraits(a, b):
    with tempfile.TemporaryDirectory() as d:
        files = [Path(d) / 'a', Path(d) / 'b']
        for f, data in zip(files, (a, b)):
            f.write_bytes(data)
        return compare_runs.only_portraits(*files)


compare_runs.CHUNK = 1 << 20
plain = world({0: b'QQ=='})
assert portraits(plain, world({0: b'QQ==', 2: b'Qg==', 3: b'Qw=='}, 12, 7)) == 2
assert portraits(world({0: b'QQ==', 2: b'Qg=='}, 11, 6), plain) == 1
assert portraits(world({0: b'QQ==', 1: b'Rg=='}, 11, 6), world({0: b'QQ==', 2: b'Qg=='}, 11, 6)) == 2
for other in (world({0: b'QQ==', 2: b'Qg=='}, 12, 6), world({0: b'QQ==', 2: b'Qg=='}, 11, 5), world({0: b'QQ=='}, 11, 6),
              world({0: b'QQ==', 2: b'Qg=='}, 11, 6, b'Bob')):
    assert portraits(plain, other) == 0
# A matching June end state cannot hide a transient March difference.
with tempfile.TemporaryDirectory() as tmp, redirect_stdout(io.StringIO()):
    a, b = Path(tmp) / 'a', Path(tmp) / 'b'
    for run in a, b:
        (run / 'save games').mkdir(parents=True)
    left = a / 'save games/autosave_1.v3'
    right = b / 'save games/autosave_2.v3'
    left.write_bytes(SAVE)
    with patch.object(compare_runs, 'read_date', return_value='March'):
        assert not compare_runs.compare_history(a, b, [])
        right.write_bytes(SAVE)
        assert compare_runs.compare_history(a, b, [])
        right.write_bytes(SAVE.replace(b'treasury=1', b'treasury=0'))
        assert not compare_runs.compare_history(a, b, [])
        (b / 'save games/autosave.v3').write_bytes(SAVE)
        try:
            compare_runs.checkpoints(b)
        except ValueError:
            pass
        else:
            raise AssertionError('ambiguous autosave date')

print('compare_test: ok')
