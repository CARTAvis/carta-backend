/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Frame/Frame.h"
#include "ImageData/Zarr/ZarrLoader.h"
#include "Region/RegionHandler.h"

#include "CommonTestUtilities.h"

using namespace carta;

namespace {

const std::filesystem::path kZarrFixture{ZARR_PIXEL_FIXTURE};

// A Zarr loader that runs `after_read` after each region spectral read
class HookedZarrLoader : public ZarrLoader {
public:
    explicit HookedZarrLoader(const std::string& filename) : ZarrLoader(filename) {
        OpenFile("");
    }

    bool GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes, const casacore::ArrayLattice<casacore::Bool>& mask,
        const casacore::IPosition& origin, std::mutex& image_mutex, std::map<CARTA::StatsType, std::vector<double>>& results,
        float& progress, const SpectralReadWanted& still_wanted) override {
        const bool read =
            ZarrLoader::GetRegionSpectralData(region_id, z_range, stokes, mask, origin, image_mutex, results, progress, still_wanted);
        if (after_read) {
            after_read();
        }
        return read;
    }

    std::function<void()> after_read;
};

class ZarrRegionSpectralProfilesTest : public ::testing::Test {
public:
    void SetUp() override {
        if (!std::filesystem::exists(kZarrFixture)) {
            GTEST_SKIP() << "carta-zarr pixel fixture not found at " << kZarrFixture;
        }
        _loader = std::make_shared<HookedZarrLoader>(kZarrFixture.string());
        _frame = std::make_shared<Frame>(0, _loader, "");
    }

    int AddRegion(CARTA::RegionType type, const std::vector<CARTA::Point>& points) {
        int region_id(-1);
        RegionState state(0, type, points, 0.0);
        EXPECT_TRUE(_handler.SetRegion(region_id, state, _frame->CoordinateSystem()));
        return region_id;
    }

    bool Require(int region_id, const std::vector<CARTA::StatsType>& stats) {
        CARTA::SetSpectralRequirements_SpectralConfig config;
        config.set_coordinate("z");
        for (const auto type : stats) {
            config.add_stats_types(type);
        }
        return _handler.SetSpectralRequirements(region_id, 0, _frame, {config});
    }

    std::vector<CARTA::SpectralProfileData> Fill(int region_id) {
        std::vector<CARTA::SpectralProfileData> messages;
        _handler.FillSpectralProfileData([&](CARTA::SpectralProfileData data) { messages.push_back(data); }, region_id, 0, false);
        return messages;
    }

    // The values of statistic `type` in the last message
    static std::vector<double> Values(const std::vector<CARTA::SpectralProfileData>& messages, CARTA::StatsType type) {
        if (!messages.empty()) {
            for (const auto& profile : messages.back().profiles()) {
                if (profile.stats_type() == type) {
                    return GetSpectralProfileValues<double>(profile);
                }
            }
        }
        ADD_FAILURE() << "no profile of " << CARTA::StatsType_Name(type);
        return {};
    }

    std::shared_ptr<HookedZarrLoader> _loader;
    std::shared_ptr<Frame> _frame;
    carta::RegionHandler _handler;
};

// What the fixture holds at (2, 2) of the first Stokes, in its two channels
const std::vector<double> kPixel{22.0, 1022.0};

} // namespace

// Each statistic of a point region is the statistic of its one pixel, not the pixel value
TEST_F(ZarrRegionSpectralProfilesTest, APointHasTheStatisticsOfOnePixel) {
    const int region_id = AddRegion(CARTA::POINT, {Message::Point(2, 2)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::NumPixels, CARTA::StatsType::Mean, CARTA::StatsType::SumSq}));
    const auto messages = Fill(region_id);
    ASSERT_FALSE(messages.empty());
    EXPECT_EQ(messages.back().progress(), 1.0f);
    EXPECT_EQ(Values(messages, CARTA::StatsType::NumPixels), std::vector<double>({1.0, 1.0}));
    EXPECT_EQ(Values(messages, CARTA::StatsType::Mean), kPixel);
    EXPECT_EQ(Values(messages, CARTA::StatsType::SumSq), std::vector<double>({kPixel[0] * kPixel[0], kPixel[1] * kPixel[1]}));
}

// A statistic that does not follow from the pixel value alone, such as Sigma, is read as for any region
TEST_F(ZarrRegionSpectralProfilesTest, APointWithSigmaIsReadAsARegion) {
    const int region_id = AddRegion(CARTA::POINT, {Message::Point(2, 2)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::Sigma, CARTA::StatsType::Mean}));
    const auto messages = Fill(region_id);
    ASSERT_FALSE(messages.empty());
    EXPECT_EQ(messages.back().progress(), 1.0f);
    EXPECT_EQ(Values(messages, CARTA::StatsType::Mean), kPixel);
}

// A profile whose requirements are removed while the loader reads it is not sent
TEST_F(ZarrRegionSpectralProfilesTest, AProfileNotWantedWhenTheReadEndsIsNotSent) {
    const int region_id = AddRegion(CARTA::RECTANGLE, {Message::Point(2, 2), Message::Point(3, 3)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::Mean}));
    _loader->after_read = [&]() { _handler.SetSpectralRequirements(region_id, 0, _frame, {}); };
    EXPECT_TRUE(Fill(region_id).empty());
}
