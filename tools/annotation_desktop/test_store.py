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
        details = {"estimate_method": "bidirectional_interpolation", "estimate_confidence": "medium",
                   "estimate_uncertainty_px": 12, "estimate_scale_uncertainty_ratio": 0.2,
                   "estimate_basis_frames": [0, 3], "estimate_reviewer_note": "前后可见帧插值"}
        with self.assertRaisesRegex(ValueError, "依据帧"):
            self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20])
        self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20],
                          estimate_details=details)
        out = self.project.export(Path(self.tmp.name) / "export", self.eid)
        rows = [json.loads(x) for x in (out / "frames.jsonl").read_text().splitlines()]
        self.assertIsNone(rows[1]["target_bbox_xywh"])
        self.assertFalse(rows[1]["bbox_valid"])
        self.assertEqual(rows[1]["estimated_bbox_xywh"], [18.0, 18.0, 20.0, 20.0])
        self.assertTrue(rows[1]["estimate_available"])
        self.assertEqual(rows[1]["estimate_basis_frames"], [0, 3])
        self.assertEqual(rows[1]["estimate_uncertainty_px"], 12.0)
        self.assertEqual(json.loads((out / "annotation_metadata.json").read_text())["incomplete_estimate_count"], 0)
        self.assertTrue(json.loads((out / "annotation_metadata.json").read_text())["draft"])
        self.assertTrue(self.project.undo(self.eid, 1))
        self.assertIsNone(self.project.frame(self.eid, 1)[0]["estimated_bbox_xywh"])
        self.assertTrue(self.project.redo(self.eid, 1))
        self.assertEqual(self.project.frame(self.eid, 1)[0]["estimate_reviewer_note"], "前后可见帧插值")
        self.project.edit(self.eid, 1, state="visible", box=[18, 18, 20, 20])
        self.assertFalse(self.project.frame(self.eid, 1)[0]["estimate_available"])
        self.assertIsNone(self.project.frame(self.eid, 1)[0]["estimate_method"])
        with self.assertRaises(ValueError):
            self.project.edit(self.eid, 2, state="full_occlusion", box=[1, 1, 4, 4])

    def test_delete_estimate_preserves_occlusion_state_and_can_be_undone(self):
        self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20],
                          estimate_details={"estimate_method": "forward_motion",
                                            "estimate_basis_frames": [0]})
        before, _ = self.project.frame(self.eid, 1)
        self.assertTrue(self.project.delete_estimate(self.eid, 1))
        cleared, _ = self.project.frame(self.eid, 1)
        self.assertEqual(cleared["target_state"], "full_occlusion")
        self.assertEqual(cleared["review_status"], before["review_status"])
        self.assertIsNone(cleared["target_bbox_xywh"])
        self.assertIsNone(cleared["estimated_bbox_xywh"])
        self.assertIsNone(cleared["estimate_method"])
        self.assertFalse(cleared["estimate_available"])
        self.assertFalse(self.project.delete_estimate(self.eid, 1))
        self.assertTrue(self.project.undo(self.eid, 1))
        self.assertEqual(self.project.frame(self.eid, 1)[0], before)
        self.assertTrue(self.project.redo(self.eid, 1))
        self.assertEqual(self.project.frame(self.eid, 1)[0], cleared)

        self.project.edit(self.eid, 2, state="full_occlusion")
        proposal, revision = self.project.frame(self.eid, 2)
        proposal["estimate_proposal_bbox_xywh"] = [19, 18, 20, 20]
        proposal["estimate_proposal_method"] = "forward_motion"
        self.project._put(self.eid, 2, proposal, revision,
                          json.dumps(self.project.frame(self.eid, 2)[0]))
        self.assertTrue(self.project.delete_estimate(self.eid, 2))
        self.assertIsNone(self.project.frame(self.eid, 2)[0]["estimate_proposal_bbox_xywh"])
        self.assertEqual(self.project.frame(self.eid, 2)[0]["target_state"], "full_occlusion")

    def test_estimate_basis_validation_and_legacy_export_gate(self):
        details = {"estimate_method": "forward_motion", "estimate_confidence": "low",
                   "estimate_uncertainty_px": 8, "estimate_scale_uncertainty_ratio": 0.1,
                   "estimate_basis_frames": [2], "estimate_reviewer_note": ""}
        with self.assertRaisesRegex(ValueError, "之前"):
            self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20],
                              estimate_details=details)
        details["estimate_basis_frames"] = [0]
        details["estimate_uncertainty_px"] = 0
        with self.assertRaisesRegex(ValueError, "大于 0"):
            self.project.edit(self.eid, 1, state="full_occlusion", estimate=[18, 18, 20, 20],
                              estimate_details=details)
        row, revision = self.project.frame(self.eid, 1)
        row.update(target_state="full_occlusion", estimated_bbox_xywh=[18, 18, 20, 20],
                   review_status="manual_confirmed_no_bbox", annotation_policy_version="1.1")
        self.project._put(self.eid, 1, row, revision, json.dumps(self.project.frame(self.eid, 1)[0]))
        metadata = json.loads((self.project.export(Path(self.tmp.name) / "legacy-estimate", self.eid) /
                               "annotation_metadata.json").read_text())
        self.assertEqual(metadata["incomplete_estimate_count"], 1)
        self.assertTrue(metadata["draft"])

    def test_forward_proposal_uses_only_full_visible_truth_and_keeps_raw_box(self):
        self.project.edit(self.eid, 1, state="visible", box=[20, 10, 20, 20])
        self.project.edit(self.eid, 2, state="partial_occlusion", visible_box=[80, 10, 10, 10])
        self.project.edit(self.eid, 3, state="full_occlusion")
        plan = self.project.plan_forward_estimates(self.eid, 3, 3)
        self.assertEqual(plan.basis_frames, (0, 1))
        self.assertEqual(plan.proposals[0][2], (40.0, 10.0, 20.0, 20.0))
        self.assertEqual(self.project.apply_forward_estimates(plan), 1)
        row = self.project.frame(self.eid, 3)[0]
        self.assertEqual(row["estimate_proposal_bbox_xywh"], [40.0, 10.0, 20.0, 20.0])
        self.assertIsNone(row["estimated_bbox_xywh"])
        self.assertIsNone(row["target_bbox_xywh"])
        pending_meta = json.loads((self.project.export(Path(self.tmp.name) / "pending-forward", self.eid) /
                                   "annotation_metadata.json").read_text())
        self.assertEqual(pending_meta["pending_estimate_proposal_count"], 1)
        self.assertTrue(pending_meta["draft"])
        self.project.edit(self.eid, 3, state="full_occlusion", estimate=[43, 12, 22, 20],
                          estimate_details={"estimate_method": "forward_motion",
                                            "estimate_basis_frames": [0, 1],
                                            "estimate_review_uses_future_frames": False})
        saved = self.project.frame(self.eid, 3)[0]
        self.assertTrue(saved["estimate_manual_adjusted"])
        self.assertEqual(saved["estimate_initial_bbox_xywh"], [40.0, 10.0, 20.0, 20.0])
        self.assertEqual(saved["estimate_generation_version"], "forward_truth_linear_v1")
        self.assertIsNone(saved["estimate_proposal_bbox_xywh"])
        self.assertIsNone(saved["estimate_uncertainty_px"])
        self.assertTrue(self.project.undo(self.eid, 3))
        self.assertEqual(self.project.frame(self.eid, 3)[0]["estimate_proposal_bbox_xywh"],
                         [40.0, 10.0, 20.0, 20.0])
        self.assertTrue(self.project.redo(self.eid, 3))
        output = self.project.export(Path(self.tmp.name) / "forward-export", self.eid)
        exported = [json.loads(line) for line in (output / "frames.jsonl").read_text().splitlines()][3]
        self.assertEqual(exported["estimate_initial_bbox_xywh"], [40.0, 10.0, 20.0, 20.0])
        self.assertTrue(exported["estimate_manual_adjusted"])
        self.assertEqual(json.loads((output / "annotation_metadata.json").read_text())[
            "incomplete_estimate_count"], 0)
        self.assertEqual(json.loads((output / "annotation_metadata.json").read_text())[
            "pending_estimate_proposal_count"], 0)
        self.project.edit(self.eid, 1, state="visible", box=[22, 10, 20, 20])
        stale = json.loads((self.project.export(Path(self.tmp.name) / "stale-forward", self.eid) /
                            "annotation_metadata.json").read_text())
        self.assertEqual(stale["stale_estimate_source_count"], 1)
        self.assertTrue(stale["draft"])
        self.assertTrue(self.project.delete_estimate(self.eid, 3))
        replacement = self.project.plan_forward_estimates(self.eid, 3, 3)
        self.assertEqual(len(replacement.proposals), 1)
        self.assertEqual(self.project.apply_forward_estimates(replacement), 1)
        self.assertIsNotNone(self.project.frame(self.eid, 3)[0]["estimate_proposal_bbox_xywh"])

    def test_forward_plan_rejects_legacy_truth_and_stale_anchors(self):
        self.project.edit(self.eid, 1, state="visible", box=[20, 10, 20, 20])
        self.project.edit(self.eid, 2, state="full_occlusion")
        plan = self.project.plan_forward_estimates(self.eid, 2, 2)
        self.project.edit(self.eid, 1, state="visible", box=[21, 10, 20, 20])
        with self.assertRaisesRegex(ValueError, "已变化"):
            self.project.apply_forward_estimates(plan)
        row, _ = self.project.frame(self.eid, 1)
        row.pop("annotation_policy_version")
        with self.project.db:
            self.project.db.execute("UPDATE frames SET data=? WHERE episode_id=? AND frame_id=?",
                                    (json.dumps(row), self.eid, 1))
        with self.assertRaisesRegex(ValueError, "连续两帧"):
            self.project.plan_forward_estimates(self.eid, 2, 2)

    def test_partial_occlusion_uses_visible_box_without_full_target_box(self):
        self.project.candidate(self.eid, 1, [11, 10, 20, 20], 0, source="siamabc")
        self.project.edit(self.eid, 1, state="partial_occlusion")
        self.assertEqual(self.project.frame(self.eid, 1)[0]["review_status"], "needs_human_review")
        self.project.edit(self.eid, 1, state="partial_occlusion",
                          visible_box=self.project.frame(self.eid, 1)[0]["candidate_bbox_xywh"])
        for fid in (2, 3):
            self.project.edit(self.eid, fid, state="visible", box=[10 + fid, 10, 20, 20])
        row = self.project.frame(self.eid, 1)[0]
        self.assertIsNone(row["target_bbox_xywh"])
        self.assertEqual(row["visible_bbox_xywh"], [11.0, 10.0, 20.0, 20.0])
        self.assertFalse(row["bbox_valid"])
        self.assertTrue(row["visible_bbox_valid"])
        self.assertEqual(row["candidate_source"], "siamabc")
        self.assertEqual(row["review_status"], "manual_confirmed_partial_visible")
        exported = self.project.export(Path(self.tmp.name) / "partial-visible", self.eid)
        meta = json.loads((exported / "annotation_metadata.json").read_text())
        self.assertFalse(meta["draft"])
        self.assertEqual(meta["incomplete_partial_bbox_count"], 0)
        self.assertEqual(meta["ground_truth_schema_version"], "1.2")

    def test_legacy_policy_frame_requires_re_review_for_v11_export(self):
        for fid in (1, 2, 3):
            self.project.edit(self.eid, fid, state="visible", box=[10 + fid, 10, 20, 20])
        row, _ = self.project.frame(self.eid, 1)
        row.pop("annotation_policy_version")
        with self.project.db:
            self.project.db.execute("UPDATE frames SET data=? WHERE episode_id=? AND frame_id=?",
                                    (json.dumps(row), self.eid, 1))
        out = self.project.export(Path(self.tmp.name) / "legacy-recheck", self.eid)
        metadata = json.loads((out / "annotation_metadata.json").read_text())
        self.assertEqual(metadata["legacy_policy_frame_count"], 1)
        self.assertTrue(metadata["draft"])
        self.project.edit(self.eid, 1, state="visible", box=row["target_bbox_xywh"])
        out = self.project.export(Path(self.tmp.name) / "rechecked", self.eid)
        self.assertFalse(json.loads((out / "annotation_metadata.json").read_text())["draft"])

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

    def test_batch_confirm_preserves_anchor_and_candidate_provenance(self):
        for fid in (1, 2, 3):
            self.project.candidate(self.eid, fid, [10 + fid, 10, 20, 20], 0,
                                   source="siamabc", model_sha256="model-hash")
        anchor = self.project.frame(self.eid, 0)[0]
        plan = self.project.plan_batch_confirm(self.eid, 0, 3)
        self.assertEqual(len(plan.candidates), 3)
        self.assertEqual(plan.preserved, (0,))
        self.assertEqual(self.project.apply_batch_confirm(plan), 3)
        self.assertEqual(self.project.frame(self.eid, 0)[0], anchor)
        row = self.project.frame(self.eid, 2)[0]
        self.assertEqual(row["target_state"], "visible")
        self.assertEqual(row["target_bbox_xywh"], [12.0, 10.0, 20.0, 20.0])
        self.assertEqual(row["visible_bbox_xywh"], row["target_bbox_xywh"])
        self.assertEqual(row["candidate_source"], "siamabc")
        self.assertEqual(row["review_method"], "batch_after_visual_review")
        self.project.undo(self.eid, 2)
        self.assertEqual(self.project.frame(self.eid, 2)[0]["review_status"], "needs_human_review")

    def test_batch_confirm_blocks_event_and_missing_candidate(self):
        self.project.candidate(self.eid, 1, [11, 10, 20, 20], 0)
        with self.assertRaisesRegex(ValueError, "第 3 帧缺少候选框"):
            self.project.plan_batch_confirm(self.eid, 0, 3)
        self.project.candidate(self.eid, 2, [12, 10, 20, 20], 0)
        self.project.candidate(self.eid, 3, [13, 10, 20, 20], 0)
        self.project.add_event(self.eid, "full_occlusion", 2, 2)
        with self.assertRaisesRegex(ValueError, "第 3 帧位于"):
            self.project.plan_batch_confirm(self.eid, 0, 3)
        self.assertEqual(self.project.frame(self.eid, 1)[0]["review_status"], "needs_human_review")

    def test_batch_confirm_rejects_stale_plan_and_jump(self):
        self.project.candidate(self.eid, 1, [11, 10, 20, 20], 0)
        self.project.candidate(self.eid, 2, [12, 10, 20, 20], 0)
        plan = self.project.plan_batch_confirm(self.eid, 0, 2)
        self.project.edit(self.eid, 1, state="visible", box=[11, 10, 20, 20])
        with self.assertRaisesRegex(ValueError, "已变化"):
            self.project.apply_batch_confirm(plan)
        self.assertEqual(self.project.frame(self.eid, 2)[0]["review_status"], "needs_human_review")
        self.project.candidate(self.eid, 3, [80, 60, 10, 10], 0)
        with self.assertRaisesRegex(ValueError, "突变"):
            self.project.plan_batch_confirm(self.eid, 1, 3)

    def test_batch_partial_uses_each_candidate_as_visible_region(self):
        for fid in (1, 2, 3):
            self.project.candidate(self.eid, fid, [10 + fid, 10, 20, 20], 0)
        plan = self.project.plan_batch_confirm(self.eid, 0, 3, "partial_occlusion")
        self.assertEqual(self.project.apply_batch_confirm(plan), 3)
        for fid in (1, 2, 3):
            row = self.project.frame(self.eid, fid)[0]
            self.assertEqual(row["target_state"], "partial_occlusion")
            self.assertIsNone(row["target_bbox_xywh"])
            self.assertEqual(row["visible_bbox_xywh"], [10.0 + fid, 10.0, 20.0, 20.0])
        meta = json.loads((self.project.export(Path(self.tmp.name) / "batch-partial", self.eid) /
                           "annotation_metadata.json").read_text())
        self.assertEqual(meta["incomplete_partial_bbox_count"], 0)
        self.assertFalse(meta["draft"])


if __name__ == "__main__":
    unittest.main()
