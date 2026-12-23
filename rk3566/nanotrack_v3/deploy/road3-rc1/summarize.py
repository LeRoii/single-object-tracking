#!/usr/bin/env python3
"""Recheck frozen host outputs offline. This file never participates in a production build."""
import argparse
from collections import Counter, defaultdict
import csv
import json
import math
from pathlib import Path
from statistics import mean

from offline import ROOT, HOST_ONLY, INPUTS, analyze, check, configuration, keyed, sha, stats, verify_runtime
from audit import verify_inputs
from verify_replay import VIDEOS, save
from verify_clips import CAPTURED
from road3 import tracking_boxes as boxes, tracking_eval, passage_annotations as pa
from road3.geometry import area, center, iou

EFFECTIVE = "e1b456c3f862a52161a3ca0cb5fa69de07588ba83db7f8eac298f69006c763d8"


def read(path):
    return json.loads(path.read_text())


def values(seq):
    if not seq:
        return None
    return dict(**stats(seq), mean=mean(seq), min=min(seq),
                p99=sorted(seq)[math.ceil(len(seq)*.99)-1])


def check_record(folder, key):
    item = read(folder/"result.json")
    files = {str(p.relative_to(folder)):sha(p) for p in sorted(folder.rglob("*"))
             if p.is_file() and p != folder/"result.json"}
    check(item[key] == files, folder)
    return item


def fixed(path, count):
    cases = {}
    for file in sorted(path.glob("*/result.json")):
        item = check_record(file.parent, "files")
        if count == 29:
            check((item["changed_api_rows"] == 0) == (item["v97_api_sha256"] == item["rc1_api_sha256"]),
                  "inconsistent adapter comparison")
        cases[file.parent.name] = dict(
            checksum=sha(file), api=item.get("api_equal", item.get("changed_api_rows") == 0),
            host=item.get("host_equal", item.get("host_records_equal")),
            **{k:item[k] for k in ("frames", "accepted", "available", "difference")})
    check(len(cases) == count, f"missing comparisons {path}")
    return dict(cases=cases, executions=count, do_track=sum(i["frames"]-1 for i in cases.values()),
                **{k:sum(i[k] for i in cases.values()) for k in ("api","host","accepted","available")},
                differences={k:v["difference"] for k,v in cases.items() if v["difference"]})


def geometry(b, dims, output):
    # CSV prints floats to six decimal places. Allow only the two possible
    # roundings within 0.001 pixel of a half-integer at 4K.
    for i, limit in enumerate(dims):
        left, size = output[i], output[i+2]
        check(0 <= left < left+size <= limit, (dims, output))
        for x, lower, upper, y in ((b[i],0,limit-1,left), (b[i]+b[i+2],left+1,limit,left+size)):
            check(abs(min(upper,max(lower,x))-y) <= .501, (b,dims,output))


def truth_at(ref, b, available, observed, valid):
    state = ref["state"]
    if state == "visible" and ref["truth"] is None:
        state = "unlabeled"
    row = dict(state=state, frame=ref["frame"], api=available, observed=observed, control_valid=valid,
               outputs={})
    for key, box in b.items():
        truth = ref["truth"]
        point = {}
        if state == "visible" and observed:
            point.update(iou=iou(box, truth), center_px=math.dist(center(box), center(truth)),
                         area_ratio=area(box)/area(truth))
        elif state == "partial_occlusion" and observed and ref["partial_center"] is not None:
            point["partial_px"] = math.dist(center(box), ref["partial_center"])
        elif state in ("full_occlusion", "out_of_view") and ref["estimate_center"] is not None:
            point["estimate_diagnostic_px"] = math.dist(center(box), ref["estimate_center"])
        row["outputs"][key] = point
    return row


def scores(points):
    result = {}
    for state in tracking_eval.STATES:
        group = [p for p in points if p["state"] == state]
        result[state] = dict(frames=len(group),
                             **{k:sum(r[k] for r in group) for k in ("observed","api","control_valid")})
        for key in points[0]["outputs"]:
            data = defaultdict(list)
            for r in group:
                for k,v in r["outputs"][key].items():
                    data[k].append(v)
            if data:
                result[state][key] = {k:values(v) for k,v in data.items()}
            if data.get("iou"):
                result[state][key].update(matches45=sum(x>=.45 for x in data["iou"]),
                                          matches50=sum(x>=.5 for x in data["iou"]))
    return result


def labels(data, vehicle):
    occ = tracking_eval.truth(data/"occ_video_1", vehicle)
    draft = {}
    for suffix in ("", "_holdback", "_audit", "_challenge"):
        base = data / ("seq8_12_occlusion"+suffix+"_v1")
        targets, _ = pa.dataset(base, [], True, None, package=pa.package_for(base))
        for name in ("8shuttle", "9convoy", "10cargo", "11line", "12cube"):
            if name in targets:
                check(name not in draft,name)
                draft[name] = targets[name]
    check(len(draft)==5 and len(occ)==10,"missing annotation packages")
    return occ,draft


def validate(folder, stage, case, inputs):
    result = check_record(folder, "sha256")
    meta = read(folder/"command.json")
    cmd = meta["command"]
    check(meta["stage_sha256"] == INPUTS and meta["case"] == case and
          cmd[1:4] == [str(stage), str(folder/"run"), str(Path(cmd[3]).parent/case["video"])] and
          cmd[4:10] == [case[k] for k in ("start0","frames","x","y","w","h")] and
          len(cmd)==13, folder)
    files = {cmd[3]:VIDEOS[case["video"]], cmd[0]:sha(Path(cmd[0]))}
    for name,digest in HOST_ONLY.items():
        files[{"detector.onnx":cmd[11],"host-manifest.json":cmd[12]}.get(
            name, str(Path(cmd[10])/name))] = digest
    check(meta["inputs"] == files, "different CPU inputs")
    for name,digest in files.items():
        if name not in inputs:
            inputs[name] = sha(Path(name))
        check(inputs[name] == digest, name)
    out = (folder/"out.log").read_text().splitlines()
    err = (folder/"err.log").read_text().splitlines()
    verify_runtime(out,cmd,True)
    check(sha(folder/"effective.json")==EFFECTIVE and
          configuration(out,stage)==read(folder/"effective.json"), "different effective controller")
    check({k:v for k,v in result.items() if k!="sha256"} ==
          analyze(folder/"run",out,err,case,True), "inconsistent callback record")
    return result,out,err


def callback(path, stage, occ, draft, inputs):
    report, all_occ, all_draft = {}, [], []
    latency, batches, status, phase, source = [], [], Counter(), Counter(), Counter()
    detector_ms, lag, callback_gaps, batch_purposes = [], [], [], Counter()
    workers = Counter()
    for case in csv.DictReader((ROOT/"offline-cases.plan").read_text().splitlines()):
        name = case["name"]
        folder = path/name
        result,out,err = validate(folder, stage, case, inputs)
        fields = dict(token.split("=") for token in next(
            s for s in err if s.startswith("AI_TRACK_INIT ")).split()[1:])
        dims = tuple(int(fields[k]) for k in ("width","height"))
        check(int(fields["stride"]) == 3*dims[0], "non-packed frame")
        diag = keyed(err, "AI_CONTROL_LIMIT")
        worker = [line.split(" requested_cpus=",1)[-1] for line in result["worker"]]
        workers.update(worker or ["not_reported"])
        with (folder/"run/frames.csv").open() as f:
            rows = list(csv.DictReader(f))
        calls = [list(map(int, s.split()[1:])) for s in out if s.startswith("CALL ")]
        key = {"11line128":"11line","click128":"car_003"}.get(name, name)
        if key in occ or key in draft:
            refs = occ[key] if key in occ else draft[key]
            check(len(refs)==len(calls),"truth length")
        points, steps, last, recoveries = [], defaultdict(list), {}, []
        for i,(r,a) in enumerate(zip(rows,calls)):
            if not i:
                continue
            enabled = bool(a[1])
            valid = r["control_valid"]=="1"
            seen = boxes.observed(r)
            eased = diag[i+1]["rect0_eased"]=="1"
            abi = {"rect0":a[3:7],"rect1":a[7:11]}
            core = {k:boxes.box(r,k+"_",True) for k in ("display","tracking","control")}
            geometry(core["control" if eased else "tracking"], dims, abi["rect0"])
            geometry(core["display"], dims, abi["rect1"])
            check(r["accepted"]!="1" or (seen and r["observation_present"]=="1"),"no observation")
            b = {k:boxes.corners(v) for k,v in {**abi,**core}.items()}
            if enabled and last:
                for k in b:
                    steps[k].append(math.dist(center(last[k]),center(b[k])))
            last = b if enabled else {}
            if r["reacquired"]=="1":
                check(valid and seen and r["observation_present"]=="1" and
                      r["control_source"]=="OBSERVATION", "no verified observation on recovery")
                recoveries.append(dict(raw0=a[0],hits=r["recovery_confirmation_hits"],
                                       path=r["accepted_observation_path"],reason=r["recovery_reason"]))
            phase[r["tracking_phase"]] += 1
            source[r["control_source"]] += 1
            status[r["detector_status"]] += 1
            latency.append((a[2],name,a[0]))
            callback_gaps.append(int(r["timestamp_ms"]) - int(rows[i-1]["timestamp_ms"]))
            if r["detector_batch_frame_id"]:
                age = int(r["detector_batch_age_ms"])
                src = int(r["detector_batch_frame_id"]) - 1
                check(0 <= src <= i and int(r["timestamp_ms"])-int(rows[src]["timestamp_ms"]) == age,
                      (name, "detector request time", a[0]))
                lag.append(i - src)
                batch_purposes[r["detector_batch_purpose"]] += 1
                detector_ms.append(float(r["detector_total_ms"]))
                batches.append((age, r["detector_status"]))
            if key in occ:
                check(refs[i]["frame"]==a[0],"occ alignment")
                points.append(truth_at(refs[i],b,enabled,seen,valid))
            elif key in draft:
                check(refs[i]["frame_id"]==a[0],"draft alignment")
                points.append(pa.measurement(r,refs[i],enabled,True))
        brief = report[name] = dict(
            checksum=sha(folder/"result.json"), resolution=dims, recoveries=recoveries,
            consecutive_api_center_step_px={k:values(v) for k,v in steps.items()},
            unavailable_control_valid_count=len(result["unavailable_control_valid"]),
            worst_raw0=max(calls[1:], key=lambda a:a[2])[0],
            **{k:v for k,v in result.items() if k not in ("sha256","worker","unavailable_control_valid")})
        if key in occ:
            brief["occ"] = scores(points)
            brief["hidden_observed_raw0"] = [p["frame"] for p in points
                                              if p["state"] in (pa.HIDDEN,pa.OUT) and p["observed"]]
            brief["out_control_raw0"] = [p["frame"] for p in points
                                         if p["state"]==pa.OUT and p["control_valid"]]
            if key==name:
                all_occ.extend(points)
        elif key in draft:
            brief["development"] = pa.stats(points)
            brief["events"] = pa.events(points)
            brief["nearer_raw0"] = {str(p["frame"]):p["nearer_neighbor"]
                                     for p in points if p["nearer_neighbor"]}
            brief["out_control_raw0"] = [p["frame"] for p in points
                                         if p["state"]==pa.OUT and p["control"]]
            if key==name:
                all_draft.extend(points)
    check(len(report)==24 and len(all_occ)==2700 and len(all_draft)==966, "sample count")
    return dict(cases=report, do_track_us=values([x[0] for x in latency]),
                init_us=values([r["init_us"] for r in report.values()]), worst=sorted(latency,reverse=True)[:10],
                detector_age_ms=values([x[0] for x in batches]), detector_status=status,
                detector_engine_ms=values(detector_ms), detector_lag_frames=values(lag),
                detector_batch_purposes=batch_purposes, worker_logs=workers,
                callback_start_gap_ms=values(callback_gaps),
                over150_by_status=Counter(x[1] for x in batches if x[0]>150), phase=phase, control_source=source,
                totals={**{k:sum(r[k] for r in report.values()) for k in
                            ("frames","frames_after_init","accepted","control_valid","available","eased",
                             "over_33333us","batches_over_150ms","unavailable_control_valid_count")},
                        **{k:sum(len(r[k]) for r in report.values()) for k in
                            ("available_not_accepted","available_control_invalid","recoveries")}},
                occ_excluding_click128=scores(all_occ), development_excluding_11line128=pa.stats(all_draft))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ("study","data","vehicle","out"):
        ap.add_argument("--"+key,required=True,type=Path)
    ap.add_argument("--only",choices=["async","serial","fixed","clips"])
    a = ap.parse_args()
    base = a.study.resolve()
    stage = base/"stage"
    verify_inputs(stage)
    result = dict(effective=EFFECTIVE, stage=INPUTS, inputs={})
    for key,num in (("fixed",29),("clips",214)):
        if not a.only or a.only==key:
            check(sha(base/"fixed/archive.json")==CAPTURED,"changed historical replay")
            result[key] = fixed(base/key,num)
    if a.only not in ("fixed","clips"):
        occ,draft = labels(a.data,a.vehicle)
        for key in ("async","serial"):
            if not a.only or a.only==key:
                result[key] = callback(base/key,stage,occ,draft,result["inputs"])
                print(key,result[key]["totals"])
    save(a.out,result)
    print(sha(a.out),a.out)


if __name__=="__main__":
    main()
