# Scenario model: training report

Dataset: 20,000 synthetic, risk-enriched trips. Test split: 20%, stratified.

## Incident type

| | Accuracy | Macro F1 |
|---|---|---|
| Majority-class baseline | 0.470 | 0.107 |
| Gradient-boosted classifier | 0.755 | 0.641 |

| Class | Precision | Recall | F1 | Test rows |
|---|---|---|---|---|
| none | 0.89 | 0.78 | 0.83 | 1881 |
| rear_end | 0.75 | 0.74 | 0.74 | 867 |
| rollover | 0.61 | 0.73 | 0.67 | 548 |
| run_off_road | 0.68 | 0.75 | 0.71 | 529 |
| jackknife | 0.52 | 0.74 | 0.61 | 162 |
| runaway | 0.19 | 0.54 | 0.29 | 13 |

Confusion matrix (rows = actual, columns = predicted):

| | none | rear_end | rollover | run_off_road | jackknife | runaway |
|---|---|---|---|---|---|---|
| **none** | 1459 | 95 | 169 | 82 | 56 | 20 |
| **rear_end** | 70 | 640 | 54 | 74 | 26 | 3 |
| **rollover** | 70 | 50 | 399 | 23 | 3 | 3 |
| **run_off_road** | 24 | 54 | 25 | 397 | 26 | 3 |
| **jackknife** | 16 | 14 | 2 | 10 | 120 | 0 |
| **runaway** | 1 | 2 | 1 | 2 | 0 | 7 |

Most informative features (permutation importance, macro F1 drop):

- friction: 0.208
- max_planned_lateral_g: 0.159
- lead_brake_hazard: 0.089
- brakes_in_curves: 0.070
- queue_ahead: 0.067
- engine_brake: 0.046
- downgrade_length_m: 0.042
- steepest_downgrade_pct: 0.035
- queue_sight_m: 0.031
- rollover_threshold_g: 0.024
- speed_mph: 0.020
- headway_s: 0.018

## Carrier cost given an incident

Mean absolute error $36,720 against a median cost of $133,046 (R² on log cost 0.89).

Labels come from a perturbed physics simulation (friction, reaction time, speed and traffic randomised), so they are noisy by design; real-world rates require real incident labels.
