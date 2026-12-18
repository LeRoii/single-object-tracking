from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from types import SimpleNamespace

from road3 import clicks


def test_compare_selected_instance_as_well_as_adoption(monkeypatch, tmp_path):
    binary = tmp_path/"probe"
    binary.write_text("stand-in")
    samples = [dict(id="one", boxes=[[1, 100, 100, 200, 200]],
                    raw=[[2, .45, 0, 0, 30, 30], [1, .8, 100, 100, 200, 200]])]

    def simulate(*args, **kwargs):
        assert kwargs["input"].splitlines()[1].startswith("2 150.0 150.0 ")
        return SimpleNamespace(returncode=0, stdout="1 1 0 UNIQUE_SAME_FRAME_CLICK\n")
    monkeypatch.setattr(clicks.subprocess, "run", simulate)
    result = clicks.replay(samples, False, [.25]*3, [.5]*3, binary)
    assert result["python"] == {"seed_correct": 1}
    assert result["mismatches"][0]["index"] == 1


def test_reject_empty_or_incomplete_click_probe(monkeypatch, tmp_path):
    binary = tmp_path/"probe"
    binary.write_text("stand-in")
    row = dict(id="one", boxes=[[0, 0, 0, 31, 90]], raw=[])
    with pytest.raises(ValueError, match="no priority"):
        clicks.replay([row], False, [.25]*3, [.5]*3, binary)
    row["boxes"][0][3] = 32
    monkeypatch.setattr(clicks.subprocess, "run", lambda *a, **k:
                        SimpleNamespace(returncode=0, stdout="", stderr=""))
    with pytest.raises(ValueError, match="incomplete"):
        clicks.replay([row], False, [.25]*3, [.5]*3, binary)
