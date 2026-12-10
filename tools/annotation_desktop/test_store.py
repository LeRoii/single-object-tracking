import json
from pathlib import Path
import sqlite3
import tempfile
import unittest

from .store import Project


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.project = Project(Path(self.tmp.name) / "work.sqlite")
        info = {"path": "/sample.mp4", "sha256": "abc", "width": 100,
                "height": 80, "fps": 25.0, "frame_count": 4}
        with self.project.db:
            self.project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
        self.eid = self.project.add_episode("car", 0, [10, 10, 20, 20])

    def tearDown(self):
        self.project.db.close()
        self.tmp.cleanup()

    def test_candidate_cannot_replace_confirmed_or_newer_edit(self):
        self.assertFalse(self.project.candidate(self.eid, 0, [11, 11, 20, 20], 1))
        self.assertTrue(self.project.candidate(self.eid, 1, [11, 11, 20, 20], 0))
        self.project.edit(self.eid, 1, state="visible", box=[12, 12, 20, 20])
        self.assertFalse(self.project.candidate(self.eid, 1, [70, 70, 10, 10], 0))
        self.assertEqual(self.project.frame(self.eid, 1)[0]["target_bbox_xywh"], [12, 12, 20, 20])

    def test_occlusion_estimate_is_not_truth_and_draft_gate(self):
        self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20])
        out = self.project.export(Path(self.tmp.name) / "export", self.eid)
        rows = [json.loads(x) for x in (out / "frames.jsonl").read_text().splitlines()]
        self.assertIsNone(rows[1]["target_bbox_xywh"])
        self.assertFalse(rows[1]["bbox_valid"])
        self.assertEqual(rows[1]["estimated_bbox_xywh"], [18.0, 18.0, 20.0, 20.0])
        self.assertTrue(json.loads((out / "annotation_metadata.json").read_text())["draft"])
        with self.assertRaises(ValueError):
            self.project.edit(self.eid, 2, state="full_occlusion", box=[1, 1, 4, 4])

    def test_import_preserves_review_status(self):
        self.project.edit(self.eid, 1, state="visible", box=[12, 12, 20, 20])
        out = self.project.export(Path(self.tmp.name) / "export", self.eid)
        other = Project(Path(self.tmp.name) / "other.sqlite")
        with other.db:
            other.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(self.project.info()),))
        eid = other.import_existing(out)
        self.assertEqual(other.frame(eid, 1)[0]["review_status"], "manual_confirmed_visible")
        other.db.close()

    def test_undo_redo_and_stale_worker_result(self):
        self.project.edit(self.eid, 1, state="visible", box=[12, 12, 20, 20])
        self.assertTrue(self.project.undo(self.eid, 1))
        self.assertEqual(self.project.frame(self.eid, 1)[0]["review_status"], "needs_human_review")
        self.assertTrue(self.project.redo(self.eid, 1))
        self.assertEqual(self.project.frame(self.eid, 1)[0]["target_bbox_xywh"], [12, 12, 20, 20])
        self.assertFalse(self.project.candidate(self.eid, 1, [20, 20, 20, 20], 0))

    def test_open_existing_recovers_data_and_rejects_other_files(self):
        self.project.edit(self.eid, 1, state="visible", box=[12, 12, 20, 20])
        reopened = Project.open_existing(self.project.path)
        self.assertEqual(reopened.frame(self.eid, 1)[0]["target_bbox_xywh"], [12, 12, 20, 20])
        reopened.db.close()

        missing = Path(self.tmp.name) / "missing.sqlite"
        with self.assertRaises(FileNotFoundError):
            Project.open_existing(missing)
        self.assertFalse(missing.exists())

        unrelated = Path(self.tmp.name) / "other.db"
        with sqlite3.connect(unrelated) as db:
            db.execute("CREATE TABLE unrelated (id INTEGER)")
        with self.assertRaises(ValueError):
            Project.open_existing(unrelated)
        with sqlite3.connect(unrelated) as db:
            tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master")}
        self.assertEqual(tables, {"unrelated"})

    def test_deleting_event_preserves_frame_truth(self):
        self.project.add_event(self.eid, "full_occlusion", 1, 2)
        event_id = self.project.events(self.eid)[0]["event_id"]
        before = self.project.frame(self.eid, 0)[0]
        self.assertTrue(self.project.delete_event(self.eid, event_id))
        self.assertFalse(self.project.events(self.eid))
        self.assertEqual(self.project.frame(self.eid, 0)[0], before)


if __name__ == "__main__":
    unittest.main()
