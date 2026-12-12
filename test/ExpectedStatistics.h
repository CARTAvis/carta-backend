/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_TEST_EXPECTEDSTATISTICS_H_
#define CARTA_TEST_EXPECTEDSTATISTICS_H_

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "Util/Message.h"

// The test images and boxes contain a multiple of four finite pixels.
inline std::map<CARTA::StatsType, double> ExpectedStatistics(const std::vector<float>& pixels) {
    std::vector<double> values(pixels.begin(), pixels.end());
    const auto n = values.size();
    auto median = [&]() {
        std::sort(values.begin(), values.end());
        return (values[n / 2 - 1] + values[n / 2]) / 2;
    };
    const double center = median();
    const double q1 = values[n / 4 - 1];
    const double q3 = values[3 * n / 4 - 1];
    for (auto& value : values) {
        value = std::abs(value - center);
    }
    return {{CARTA::StatsType::Median, center}, {CARTA::StatsType::Q1, q1}, {CARTA::StatsType::Q3, q3},
        {CARTA::StatsType::Quartile, q3 - q1}, {CARTA::StatsType::MedAbsDevMed, median()}};
}

#endif // CARTA_TEST_EXPECTEDSTATISTICS_H_
