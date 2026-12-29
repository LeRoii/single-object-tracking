from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from road3.sensitivity import group_effect, run


def test_remove_each_parent_without_masking_class_imbalance():
    def roi(i, labels):
        return dict(id=i, group=str(i // 2), boxes=[[c, 0, 0, 50, 50] for c in labels],
                    ignore=[], raw=[])
    base = [roi(0, [0, 1]), roi(1, [0]), roi(2, [0, 2])]
    candidate = [dict(row, raw=[[0, .8, 0, 0, 50, 50]]) if row["id"] == 2 else row
                 for row in base]
    stats = group_effect(base, candidate)["by_class"]
    assert stats[0]["parents"] == 2
    assert stats[0]["largest_share"] == pytest.approx(2/3)
    assert stats[0]["gain"] == pytest.approx(1/3)
    assert stats[0]["gain_without_one_min"] == 0
    assert stats[0]["gain_without_one_max"] == 1
    assert stats[1]["parents"] == 1 and stats[1]["gain_without_one_max"] is None
    with pytest.raises(ValueError, match="unpaired truth"):
        group_effect(base, candidate[::-1])


def test_only_automatic_unmasked_proxy(tmp_path):
    from argparse import Namespace
    (tmp_path/"report.json").write_text('{"scope":"reviewed frozen"}')
    with pytest.raises(ValueError, match="only unmasked"):
        run(Namespace(root=tmp_path))
