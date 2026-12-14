#!/usr/bin/env python3
"""Golden test for tools/eval/detect_eval.py on the deterministic toy fixture.

The expected numbers are derived by hand (see README "Toy fixture"):
  - six ground-truth boxes, all class 0, sizes 4 / 7.9 / 10 / 8 / 32 / 40 px,
  - exact matches for five of them,
  - a duplicate (second box on the 10 px object) -> false positive,
  - a pure false positive,
  - a >32 px box matched at IoU 0.4 -> never a match at 0.5 or above,
  - a detection at conf 0.30 (below the 0.4 recall threshold) on an object
    that a 0.80 detection already covers -> duplicate, false positive.

Expected: AP50-95 = 1.0 for <8, 8-16 and 16-32, 0.0 for >32, 0.8333 global;
recall@0.4 = 1.0 / 1.0 / 1.0 / 0.0, global 5/6.
The CSV input path produces exactly the same result.
"""

import csv
import json
import os
import subprocess
import sys
import tempfile

EPS = 1e-9
HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "detect_eval.py")
FIXTURE = os.path.join(HERE, "..", "fixtures", "toy")

EXPECTED_BUCKETS = {
    "<8":    {"gt": 2, "det": 4, "tp": 2, "ap": 1.0, "recall": 1.0},
    "8-16":  {"gt": 2, "det": 3, "tp": 2, "ap": 1.0, "recall": 1.0},
    "16-32": {"gt": 1, "det": 2, "tp": 1, "ap": 1.0, "recall": 1.0},
    ">32":   {"gt": 1, "det": 0, "tp": 0, "ap": 0.0, "recall": 0.0},
}


def run_tool(predictions_path):
    handle = tempfile.NamedTemporaryFile(suffix=".json", delete=False)
    handle.close()
    command = [
        sys.executable, TOOL,
        "--images", os.path.join(FIXTURE, "images"),
        "--labels", os.path.join(FIXTURE, "labels"),
        "--predictions", predictions_path,
        "--json", handle.name,
        "--quiet",
    ]
    completed = subprocess.run(command, capture_output=True, text=True)
    if completed.returncode != 0:
        raise AssertionError("detect_eval failed (%d): %s%s" % (
            completed.returncode, completed.stdout, completed.stderr))
    with open(handle.name, "r", encoding="utf-8") as stream:
        result = json.load(stream)
    os.unlink(handle.name)
    return result


def require_close(actual, expected, label):
    if actual is None or abs(actual - expected) > EPS:
        raise AssertionError("%s: expected %.6f, got %r" % (label, expected, actual))


def require_equal(actual, expected, label):
    if actual != expected:
        raise AssertionError("%s: expected %r, got %r" % (label, expected, actual))


def check(result, label):
    for name, expected in EXPECTED_BUCKETS.items():
        entry = result["buckets"][name]
        require_equal(entry["gt"], expected["gt"], "%s gt" % name)
        require_equal(entry["det"], expected["det"], "%s det" % name)
        require_equal(entry["tp"], expected["tp"], "%s tp" % name)
        require_close(entry["ap5095"], expected["ap"], "%s ap5095" % name)
        require_close(entry["recall"], expected["recall"], "%s recall" % name)

    require_equal(result["global"]["gt"], 6, "global gt")
    require_equal(result["global"]["det"], 9, "global det")
    require_close(result["global"]["ap5095"], 5.0 / 6.0, "global ap5095")
    require_close(result["global"]["recall"], 5.0 / 6.0, "global recall")
    require_equal(result["global"]["recall_hits"], 5, "global hits")
    require_equal(result["global"]["recall_total"], 6, "global total")
    print("%s: AP50-95 1.0/1.0/1.0/0.0, global %.4f, recall %.4f" % (
        label, result["global"]["ap5095"], result["global"]["recall"]))


def write_csv_predictions():
    with open(os.path.join(FIXTURE, "predictions.json"), "r", encoding="utf-8") as stream:
        predictions = json.load(stream)
    handle = tempfile.NamedTemporaryFile(suffix=".csv", delete=False, mode="w",
                                        newline="", encoding="utf-8")
    writer = csv.writer(handle)
    writer.writerow(["image", "class", "conf", "x1", "y1", "x2", "y2"])
    for item in predictions:
        writer.writerow([item["image"], item["class"], item["conf"],
                         item["x1"], item["y1"], item["x2"], item["y2"]])
    handle.close()
    return handle.name


def main():
    check(run_tool(os.path.join(FIXTURE, "predictions.json")), "json input")
    csv_path = write_csv_predictions()
    try:
        check(run_tool(csv_path), "csv input")
    finally:
        os.unlink(csv_path)
    print("eval_harness_fixture passed")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print("eval_harness_fixture FAILED: %s" % error, file=sys.stderr)
        sys.exit(1)
