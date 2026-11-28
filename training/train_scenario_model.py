#!/usr/bin/env python3
"""Train and evaluate models on the synthetic scenario dataset.

    tv-scenario dataset --n 20000 --seed 7 --out training/scenarios_20k.csv
    python training/train_scenario_model.py training/scenarios_20k.csv --out training/out

Two models:
  1. Incident type (none / rear_end / rollover / run_off_road / jackknife / runaway) from trip
     features, with a gradient-boosted classifier. Reported against a majority-class baseline.
  2. Carrier cost given an incident, with a gradient-boosted regressor.

Writes a metrics report (JSON + Markdown) and, if skl2onnx is installed, an ONNX export of the
classifier that a .NET IRiskModel implementation can load with ONNX Runtime.

The dataset is risk-enriched synthetic data (about half the trips end in an incident, versus a
tiny fraction in reality), so the absolute rates are not real-world rates. What it shows is that
the features carry the signal the physics put there, and it gives a pipeline to retrain on real
labelled incidents.
"""
import argparse
import json
import os

import numpy as np
import pandas as pd
from sklearn.dummy import DummyClassifier
from sklearn.ensemble import HistGradientBoostingClassifier, HistGradientBoostingRegressor
from sklearn.inspection import permutation_importance
from sklearn.metrics import (accuracy_score, classification_report, confusion_matrix, f1_score,
                             mean_absolute_error, r2_score)
from sklearn.model_selection import train_test_split

CATEGORICAL = ["surface", "cargo"]
NUMERIC = ["friction", "visibility_m", "night", "load_fraction", "gross_mass_kg", "rollover_threshold_g",
           "speed_mph", "headway_s", "curve_compliance", "fatigued", "distracted", "engine_brake",
           "brakes_in_curves", "min_radius_m", "max_planned_lateral_g", "steepest_downgrade_pct",
           "downgrade_length_m", "queue_ahead", "queue_sight_m", "lead_brake_hazard"]
CLASSES = ["none", "rear_end", "rollover", "run_off_road", "jackknife", "runaway"]


def features(df):
    x = df[NUMERIC].astype(float).copy()
    for col in CATEGORICAL:
        for v in sorted(df[col].unique()):
            x[f"{col}={v}"] = (df[col] == v).astype(float)
    return x


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("--out", default="training/out")
    ap.add_argument("--seed", type=int, default=7)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)

    df = pd.read_csv(a.csv)
    x = features(df)
    y = df["outcome"]
    x_tr, x_te, y_tr, y_te = train_test_split(x, y, test_size=0.2, random_state=a.seed, stratify=y)

    baseline = DummyClassifier(strategy="most_frequent").fit(x_tr, y_tr)
    clf = HistGradientBoostingClassifier(max_iter=400, learning_rate=0.06, max_leaf_nodes=48,
                                         class_weight="balanced", random_state=a.seed)
    clf.fit(x_tr, y_tr)
    pred = clf.predict(x_te)
    labels = [c for c in CLASSES if c in set(y)]
    report = classification_report(y_te, pred, labels=labels, output_dict=True, zero_division=0)
    cm = confusion_matrix(y_te, pred, labels=labels)

    imp = permutation_importance(clf, x_te.iloc[:2000], y_te.iloc[:2000], n_repeats=4, random_state=a.seed,
                                 scoring="f1_macro")
    top = sorted(zip(x.columns, imp.importances_mean), key=lambda t: -t[1])[:12]

    # Cost given an incident.
    inc = df[df["outcome"] != "none"]
    xi = features(inc)
    xi["impact_speed_mph"] = inc["impact_speed_mph"]
    for c in CLASSES[1:]:
        xi[f"outcome={c}"] = (inc["outcome"] == c).astype(float)
    xc_tr, xc_te, yc_tr, yc_te = train_test_split(xi, inc["carrier_cost_usd"], test_size=0.2, random_state=a.seed)
    reg = HistGradientBoostingRegressor(max_iter=300, learning_rate=0.08, random_state=a.seed)
    reg.fit(xc_tr, np.log1p(yc_tr))
    cost_pred = np.expm1(reg.predict(xc_te))

    metrics = {
        "rows": int(len(df)),
        "class_counts": {k: int(v) for k, v in y.value_counts().items()},
        "incident_type": {
            "accuracy": accuracy_score(y_te, pred),
            "macro_f1": f1_score(y_te, pred, average="macro"),
            "baseline_accuracy": accuracy_score(y_te, baseline.predict(x_te)),
            "baseline_macro_f1": f1_score(y_te, baseline.predict(x_te), average="macro"),
            "per_class": {k: {m: report[k][m] for m in ("precision", "recall", "f1-score", "support")} for k in labels},
            "labels": labels,
            "confusion_matrix": cm.tolist(),
            "top_features": [{"feature": f, "importance": float(v)} for f, v in top],
        },
        "carrier_cost": {
            "mae_usd": float(mean_absolute_error(yc_te, cost_pred)),
            "median_cost_usd": float(np.median(yc_te)),
            "r2_log": float(r2_score(np.log1p(yc_te), np.log1p(cost_pred))),
        },
    }
    with open(os.path.join(a.out, "metrics.json"), "w") as fh:
        json.dump(metrics, fh, indent=2)

    it = metrics["incident_type"]
    lines = [
        "# Scenario model: training report", "",
        f"Dataset: {metrics['rows']:,} synthetic, risk-enriched trips. Test split: 20%, stratified.", "",
        "## Incident type", "",
        f"| | Accuracy | Macro F1 |", "|---|---|---|",
        f"| Majority-class baseline | {it['baseline_accuracy']:.3f} | {it['baseline_macro_f1']:.3f} |",
        f"| Gradient-boosted classifier | {it['accuracy']:.3f} | {it['macro_f1']:.3f} |", "",
        "| Class | Precision | Recall | F1 | Test rows |", "|---|---|---|---|---|",
    ]
    for k in labels:
        p = it["per_class"][k]
        lines.append(f"| {k} | {p['precision']:.2f} | {p['recall']:.2f} | {p['f1-score']:.2f} | {int(p['support'])} |")
    lines += ["", "Confusion matrix (rows = actual, columns = predicted):", "",
              "| | " + " | ".join(labels) + " |", "|---" * (len(labels) + 1) + "|"]
    for k, row in zip(labels, it["confusion_matrix"]):
        lines.append(f"| **{k}** | " + " | ".join(str(v) for v in row) + " |")
    lines += ["", "Most informative features (permutation importance, macro F1 drop):", ""]
    lines += [f"- {t['feature']}: {t['importance']:.3f}" for t in it["top_features"]]
    cc = metrics["carrier_cost"]
    lines += ["", "## Carrier cost given an incident", "",
              f"Mean absolute error ${cc['mae_usd']:,.0f} against a median cost of ${cc['median_cost_usd']:,.0f} "
              f"(R² on log cost {cc['r2_log']:.2f}).", "",
              "Labels come from a perturbed physics simulation (friction, reaction time, speed and traffic "
              "randomised), so they are noisy by design; real-world rates require real incident labels."]
    with open(os.path.join(a.out, "REPORT.md"), "w") as fh:
        fh.write("\n".join(lines) + "\n")

    try:
        from skl2onnx import to_onnx
        onx = to_onnx(clf, x_tr.iloc[:1].astype(np.float32).values, target_opset=17,
                      options={id(clf): {"zipmap": False}})
        with open(os.path.join(a.out, "incident_type.onnx"), "wb") as fh:
            fh.write(onx.SerializeToString())
        with open(os.path.join(a.out, "incident_type.features.json"), "w") as fh:
            json.dump({"features": list(x.columns), "classes": [str(c) for c in clf.classes_]}, fh, indent=2)
        onnx_note = "exported incident_type.onnx"
    except Exception as e:  # skl2onnx optional
        onnx_note = f"ONNX export skipped ({e.__class__.__name__}: {e})"

    print(f"incident type: accuracy {it['accuracy']:.3f} (baseline {it['baseline_accuracy']:.3f}), "
          f"macro F1 {it['macro_f1']:.3f} (baseline {it['baseline_macro_f1']:.3f})")
    print(f"carrier cost: MAE ${cc['mae_usd']:,.0f} vs median ${cc['median_cost_usd']:,.0f}")
    print(onnx_note)
    print("top features:", ", ".join(t["feature"] for t in it["top_features"][:6]))


if __name__ == "__main__":
    main()
