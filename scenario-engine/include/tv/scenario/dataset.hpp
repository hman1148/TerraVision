#pragma once

#include <cstdint>
#include <ostream>
#include <string>

namespace tv::scenario {

struct DatasetOptions {
    int count = 20'000;
    uint32_t seed = 7;
};

struct DatasetSummary {
    int rows = 0;
    int byOutcome[6] = {0, 0, 0, 0, 0, 0};  // indexed by IncidentType
};

/**
 * Writes a labelled synthetic dataset as CSV: one row per randomly generated road stretch, weather,
 * truck, load and driver. Features are what a fleet would know before the trip; labels come from a
 * perturbed "actual" world (friction, reaction time, speed and rollover threshold randomised, traffic
 * events drawn at random), so the label is not a deterministic function of the features.
 */
DatasetSummary writeDataset(std::ostream& out, const DatasetOptions& opt);

}  // namespace tv::scenario
