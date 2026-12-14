#!/usr/bin/env python3
"""Detection-quality evaluation for the sunone aimbot (2026-12-14).

What this tool answers: for a fixed set of images, YOLO labels and YOLO-style
predictions, what is the detection quality **by native-pixel object size**?

Why not COCO "small": COCO defines small in *source-image* pixels, our detector
sees a 320-letterboxed frame, so a COCO bucket says nothing about us. Here the
bucket comes from the reference box measured in native image pixels, and every
box is bucketed the same way regardless of the letterbox.

Inputs
  --images DIR        image files (png/jpg/bmp/gif); name = stem
  --labels DIR        YOLO txt with the same stem: "class cx cy w h" (normalized)
  --predictions FILE  .json list or .csv with columns
                      image,class,conf,x1,y1,x2,y2 (pixels, image coordinates)

Outputs
  AP50-95 per bucket (<8, 8-16, 16-32, >32), recall at --conf, GT and detection
  counts per bucket, global AP and recall. Human table on stdout, same data as
  JSON with --json.

Matching rule (documented so a fixture can be checked by hand)
  Per image, per class, per IoU threshold: detections are sorted by confidence
  (descending, stable). Each detection is greedily matched to the unmatched
  ground-truth box with the highest IoU >= threshold. One box, one match: a
  second detection of the same object is a false positive.
  A detection that matched a GT outside the bucket being scored is *ignored*
  for that bucket (neither TP nor FP); a detection that matched nothing is a
  false positive.

Not proved by any number this tool prints: mAP on a game dataset is not
in-game quality. There is no notion of a useful target (head vs wall), no
occlusion handling, no timing, no tracker interaction. A higher AP here can
still be a worse aimbot.
"""

import argparse
import csv
import json
import math
import os
import struct
import sys
from dataclasses import dataclass

BUCKET_EDGES = [(0.0, 8.0, "<8"), (8.0, 16.0, "8-16"), (16.0, 32.0, "16-32"), (32.0, math.inf, ">32")]
IOU_THRESHOLDS = [0.5 + 0.05 * i for i in range(10)]


@dataclass
class Box:
    cls: int
    x1: float
    y1: float
    x2: float
    y2: float
    conf: float = 1.0

    @property
    def size(self) -> float:
        """Reference size in native pixels: the side of the equal-area square."""
        return math.sqrt(max(0.0, (self.x2 - self.x1)) * max(0.0, (self.y2 - self.y1)))


def bucket_of(size: float) -> str:
    # Boundaries belong to the lower bucket: 8.0 is 8-16, 32.0 is 16-32,
    # ">32" starts strictly above 32. Documented in the README.
    if size < 8.0:
        return "<8"
    if size < 16.0:
        return "8-16"
    if size <= 32.0:
        return "16-32"
    return ">32"


def iou(a: Box, b: Box) -> float:
    ix1 = max(a.x1, b.x1)
    iy1 = max(a.y1, b.y1)
    ix2 = min(a.x2, b.x2)
    iy2 = min(a.y2, b.y2)
    iw = ix2 - ix1
    ih = iy2 - iy1
    if iw <= 0.0 or ih <= 0.0:
        return 0.0
    inter = iw * ih
    area_a = max(0.0, a.x2 - a.x1) * max(0.0, a.y2 - a.y1)
    area_b = max(0.0, b.x2 - b.x1) * max(0.0, b.y2 - b.y1)
    union = area_a + area_b - inter
    return inter / union if union > 0.0 else 0.0


# ---------------------------------------------------------------- image sizes
def image_size(path: str):
    with open(path, "rb") as handle:
        head = handle.read(32)
        if head[:8] == b"\x89PNG\r\n\x1a\n" and head[12:16] == b"IHDR":
            width, height = struct.unpack(">II", head[16:24])
            return int(width), int(height)
        if head[:2] == b"BM":
            handle.seek(18)
            width, height = struct.unpack("<ii", handle.read(8))
            return abs(int(width)), abs(int(height))
        if head[:6] in (b"GIF87a", b"GIF89a"):
            width, height = struct.unpack("<HH", head[6:10])
            return int(width), int(height)
        if head[:2] == b"\xff\xd8":
            return _jpeg_size(handle)
    raise ValueError("unsupported image format: %s (pass --image-size WxH)" % path)


def _jpeg_size(handle):
    handle.seek(2)
    while True:
        marker = handle.read(2)
        if len(marker) < 2 or marker[0] != 0xFF:
            raise ValueError("malformed JPEG")
        code = marker[1]
        if code in (0xD8, 0xD9):
            continue
        length_bytes = handle.read(2)
        if len(length_bytes) < 2:
            raise ValueError("malformed JPEG")
        length = struct.unpack(">H", length_bytes)[0]
        if 0xC0 <= code <= 0xCF and code not in (0xC4, 0xC8, 0xCC):
            payload = handle.read(5)
            height, width = struct.unpack(">HH", payload[1:5])
            return int(width), int(height)
        handle.seek(length - 2, os.SEEK_CUR)


# ---------------------------------------------------------------- input files
def load_ground_truth(labels_dir: str, images_dir: str, override_size):
    images = {}
    for name in sorted(os.listdir(images_dir)):
        stem, ext = os.path.splitext(name)
        if ext.lower() in (".png", ".jpg", ".jpeg", ".bmp", ".gif"):
            images[stem] = name
    boxes = {}
    for stem, image_name in images.items():
        label_path = os.path.join(labels_dir, stem + ".txt")
        if override_size is not None:
            width, height = override_size
        else:
            width, height = image_size(os.path.join(images_dir, image_name))
        entries = []
        if os.path.exists(label_path):
            with open(label_path, "r", encoding="utf-8") as handle:
                for line in handle:
                    parts = line.split()
                    if len(parts) < 5:
                        continue
                    cls = int(float(parts[0]))
                    cx, cy, bw, bh = (float(v) for v in parts[1:5])
                    x1 = (cx - bw * 0.5) * width
                    y1 = (cy - bh * 0.5) * height
                    x2 = (cx + bw * 0.5) * width
                    y2 = (cy + bh * 0.5) * height
                    entries.append(Box(cls, x1, y1, x2, y2))
        boxes[stem] = entries
    return boxes


def load_predictions(path: str):
    predictions = {}
    if path.lower().endswith(".json"):
        with open(path, "r", encoding="utf-8") as handle:
            data = json.load(handle)
        for item in data:
            stem = os.path.splitext(os.path.basename(str(item["image"])))[0]
            predictions.setdefault(stem, []).append(
                Box(int(item["class"]), float(item["x1"]), float(item["y1"]),
                    float(item["x2"]), float(item["y2"]), float(item["conf"])))
    else:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            for row in csv.DictReader(handle):
                stem = os.path.splitext(os.path.basename(row["image"]))[0]
                predictions.setdefault(stem, []).append(
                    Box(int(float(row["class"])), float(row["x1"]), float(row["y1"]),
                        float(row["x2"]), float(row["y2"]), float(row["conf"])))
    for entries in predictions.values():
        entries.sort(key=lambda box: -box.conf)
    return predictions


# ------------------------------------------------------------------- matching
def match_image(ground_truth, predictions, threshold):
    """Greedy one-to-one matching; returns [(det_index, gt_index or None)]."""
    matched_gt = [False] * len(ground_truth)
    matches = []
    for det_index, det in enumerate(predictions):
        best_iou = 0.0
        best_gt = None
        for gt_index, gt in enumerate(ground_truth):
            if matched_gt[gt_index] or gt.cls != det.cls:
                continue
            value = iou(det, gt)
            if value > best_iou:
                best_iou = value
                best_gt = gt_index
        if best_gt is not None and best_iou + 1e-9 >= threshold:
            matched_gt[best_gt] = True
            matches.append((det_index, best_gt))
        else:
            matches.append((det_index, None))
    return matches


def average_precision(flags, n_gt):
    """All-point interpolated AP: flags are (confidence-sorted) True for TP."""
    if n_gt <= 0:
        return None
    tp_cum = 0
    fp_cum = 0
    points = []
    for is_tp in flags:
        if is_tp:
            tp_cum += 1
        else:
            fp_cum += 1
        points.append((tp_cum / n_gt, tp_cum / (tp_cum + fp_cum)))
    precision_envelope = []
    best = 0.0
    for recall, precision in reversed(points):
        best = max(best, precision)
        precision_envelope.append((recall, best))
    precision_envelope.reverse()
    ap = 0.0
    previous_recall = 0.0
    for recall, precision in precision_envelope:
        if recall > previous_recall:
            ap += (recall - previous_recall) * precision
            previous_recall = recall
    return ap


# ---------------------------------------------------------------- evaluation
def evaluate(ground_truth, predictions, conf_threshold):
    all_gt = [gt for entries in ground_truth.values() for gt in entries]
    classes = sorted({gt.cls for gt in all_gt})
    per_threshold = {threshold: {} for threshold in IOU_THRESHOLDS}

    for threshold in IOU_THRESHOLDS:
        per_image = {}
        for stem, gts in ground_truth.items():
            per_image[stem] = match_image(gts, predictions.get(stem, []), threshold)
        per_threshold[threshold] = per_image

    def class_curve(cls, bucket_name, threshold, match_table):
        flags = []
        for stem, gts in ground_truth.items():
            class_gts = [gt for gt in gts if gt.cls == cls]
            dets = predictions.get(stem, [])
            if not class_gts and not any(det.cls == cls for det in dets):
                continue
            match_of = {det_index: gt_index for det_index, gt_index in match_table.get(stem, [])}
            for det_index, det in enumerate(dets):
                if det.cls != cls:
                    continue
                gt_index = match_of.get(det_index)
                if gt_index is None:
                    flags.append((det.conf, False))
                    continue
                gt_bucket = bucket_of(gts[gt_index].size)
                if bucket_name is not None and gt_bucket != bucket_name:
                    continue  # matched outside the bucket: ignored here
                flags.append((det.conf, True))
        flags.sort(key=lambda item: -item[0])
        return [is_tp for _, is_tp in flags]

    def ap_for(bucket_name, threshold):
        values = []
        for cls in classes:
            n_gt = sum(1 for gt in all_gt if gt.cls == cls and
                       (bucket_name is None or bucket_of(gt.size) == bucket_name))
            if n_gt == 0:
                continue
            flags = class_curve(cls, bucket_name, threshold, per_threshold[threshold])
            value = average_precision(flags, n_gt)
            if value is not None:
                values.append(value)
        return sum(values) / len(values) if values else None

    def recall_for(bucket_name):
        total = 0
        hit = 0
        for stem, gts in ground_truth.items():
            dets = predictions.get(stem, [])
            for det_index, gt_index in per_threshold[0.5].get(stem, []):
                if gt_index is None or det_index >= len(dets):
                    continue
                gt = gts[gt_index]
                if bucket_name is not None and bucket_of(gt.size) != bucket_name:
                    continue
                if dets[det_index].conf + 1e-12 < conf_threshold:
                    continue
                hit += 1
            for gt in gts:
                if bucket_name is None or bucket_of(gt.size) == bucket_name:
                    total += 1
        return (hit / total) if total else None, hit, total

    buckets = {}
    for _, _, name in BUCKET_EDGES:
        bucket_gts = [gt for gt in all_gt if bucket_of(gt.size) == name]
        det_count = sum(1 for entries in predictions.values() for det in entries
                        if bucket_of(det.size) == name)
        tp_count = sum(1 for stem, matches in per_threshold[0.5].items()
                       for det_index, gt_index in matches
                       if gt_index is not None and det_index < len(predictions.get(stem, []))
                       and bucket_of(ground_truth[stem][gt_index].size) == name)
        aps = [ap_for(name, threshold) for threshold in IOU_THRESHOLDS]
        aps = [value for value in aps if value is not None]
        recall, hit, total = recall_for(name)
        buckets[name] = {
            "gt": len(bucket_gts),
            "det": det_count,
            "tp": tp_count,
            "ap5095": (sum(aps) / len(aps)) if aps else None,
            "recall": recall,
            "recall_hits": hit,
            "recall_total": total,
        }

    aps = [ap_for(None, threshold) for threshold in IOU_THRESHOLDS]
    aps = [value for value in aps if value is not None]
    recall, hit, total = recall_for(None)
    global_result = {
        "gt": len(all_gt),
        "det": sum(len(entries) for entries in predictions.values()),
        "ap5095": (sum(aps) / len(aps)) if aps else None,
        "recall": recall,
        "recall_hits": hit,
        "recall_total": total,
    }
    return {"global": global_result, "buckets": buckets, "classes": classes}


# ---------------------------------------------------------------------- main
def format_value(value, digits=4):
    if value is None:
        return "-"
    return ("{0:." + str(digits) + "f}").format(value)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Detection quality by native-pixel size bucket.")
    parser.add_argument("--images", required=True)
    parser.add_argument("--labels", required=True)
    parser.add_argument("--predictions", required=True)
    parser.add_argument("--image-size", default=None, help="WxH override when the format is unreadable")
    parser.add_argument("--conf", type=float, default=0.4, help="recall confidence threshold (default 0.4)")
    parser.add_argument("--json", default=None, help="write the result as JSON")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv)

    override = None
    if args.image_size:
        width, height = args.image_size.lower().split("x")
        override = (int(width), int(height))

    ground_truth = load_ground_truth(args.labels, args.images, override)
    predictions = load_predictions(args.predictions)
    result = evaluate(ground_truth, predictions, args.conf)
    result["config"] = {
        "conf_threshold": args.conf,
        "iou_thresholds": IOU_THRESHOLDS,
        "matching": "greedy one-to-one by confidence, IoU>=threshold, per class",
        "size_metric": "sqrt(width*height) in native pixels",
        "buckets": [name for _, _, name in BUCKET_EDGES],
    }

    if not args.quiet:
        print("images=%d gt=%d detections=%d classes=%s conf=%.2f" % (
            len(ground_truth), result["global"]["gt"], result["global"]["det"],
            ",".join(str(cls) for cls in result["classes"]) or "-", args.conf))
        print("%-8s %5s %5s %5s %9s %8s %8s" % ("bucket", "gt", "det", "tp", "AP50-95", "recall", "hits"))
        for _, _, name in BUCKET_EDGES:
            entry = result["buckets"][name]
            print("%-8s %5d %5d %5d %9s %8s %4d/%-4d" % (
                name, entry["gt"], entry["det"], entry["tp"],
                format_value(entry["ap5095"]), format_value(entry["recall"]),
                entry["recall_hits"], entry["recall_total"]))
        print("global   %5d %5d %5s %9s %8s %4d/%-4d" % (
            result["global"]["gt"], result["global"]["det"], "-",
            format_value(result["global"]["ap5095"]),
            format_value(result["global"]["recall"]),
            result["global"]["recall_hits"], result["global"]["recall_total"]))

    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(result, handle, indent=2, sort_keys=True)
            handle.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
