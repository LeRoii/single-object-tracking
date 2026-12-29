from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from road3.historical import callbacks


def end(call, ep, index, start):
    return (f"CALL_END call={call} episode={ep} index={index} begin_us={start} "
            f"mono_us={start+20} callback_us=20 result=1")


def test_start_intervals_exclude_init_and_idle_time():
    events = [end(1, 1, 0, 0), "STATUS ready", end(2, 1, 1, 100), end(3, 1, 2, 150),
              end(17, 2, 0, 550), end(18, 2, 1, 700), end(19, 2, 2, 760)]
    assert [row[-1] for row in callbacks(events)] == [0, 0, 50, 0, 0, 60]


@pytest.mark.parametrize("wrong", [
    end(1, 1, 1, 20), end(2, 1, 1, 15), end(3, 1, 1, 40),
    end(2, 1, 3, 20), end(2, 2, 1, 40),
    end(2, 1, 1, 20).replace("callback_us=20", "callback_us=30"),
])
def test_reject_misaligned_callbacks(wrong):
    with pytest.raises(ValueError):
        list(callbacks([end(1, 1, 0, 0), wrong]))
