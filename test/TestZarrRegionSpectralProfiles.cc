/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <casacore/images/Images/SubImage.h>

#include "Frame/Frame.h"
#include "ImageData/Zarr/ZarrLoader.h"
#include "ImageStats/StatsCalculator.h"
#include "Region/RegionHandler.h"

#include "CommonTestUtilities.h"

using namespace carta;

namespace {

const std::filesystem::path kZarrFixture{ZARR_PIXEL_FIXTURE};

// A Zarr loader that runs `after_read` after each region spectral read, and `after_cursor_read` after each
// cursor spectral read. `after_cursor_read` is given the read's progress callback.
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

    bool GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
        std::mutex& image_mutex, const SpectralReadProgress& progress) override {
        if (!ZarrLoader::GetCursorSpectralData(data, stokes, cursor_x, count_x, cursor_y, count_y, image_mutex, progress)) {
            return false;
        }
        return !after_cursor_read || after_cursor_read(progress);
    }

    // The number of regions whose profiles the loader keeps
    std::size_t Paces() {
        return _region_spectral_paces.Count();
    }

    std::function<void()> after_read;
    std::function<bool(const SpectralReadProgress&)> after_cursor_read;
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

    // The values of statistic `type` in `message`
    static std::vector<double> Values(const CARTA::SpectralProfileData& message, CARTA::StatsType type) {
        for (const auto& profile : message.profiles()) {
            if (profile.stats_type() == type) {
                return GetSpectralProfileValues<double>(profile);
            }
        }
        ADD_FAILURE() << "no profile of " << CARTA::StatsType_Name(type);
        return {};
    }

    // The values of statistic `type` in the last message
    static std::vector<double> Values(const std::vector<CARTA::SpectralProfileData>& messages, CARTA::StatsType type) {
        if (messages.empty()) {
            ADD_FAILURE() << "no message";
            return {};
        }
        return Values(messages.back(), type);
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

    // Sigma is the one casacore gives over the same pixel
    auto image = _loader->GetImage();
    ASSERT_NE(image, nullptr);
    const auto sigma = Values(messages, CARTA::StatsType::Sigma);
    ASSERT_EQ(sigma.size(), kPixel.size());
    for (int z = 0; z < static_cast<int>(kPixel.size()); ++z) {
        casacore::SubImage<float> pixel(*image, casacore::Slicer(casacore::IPosition(4, 2, 2, z, 0), casacore::IPosition(4, 1, 1, 1, 1)));
        std::map<CARTA::StatsType, std::vector<double>> expected;
        ASSERT_TRUE(CalcStatsValues(expected, {CARTA::StatsType::Sigma}, pixel, false));
        const double value = expected[CARTA::StatsType::Sigma][0];
        if (std::isnan(value)) {
            EXPECT_TRUE(std::isnan(sigma[z])) << "z=" << z << " sigma=" << sigma[z];
        } else {
            EXPECT_DOUBLE_EQ(sigma[z], value) << "z=" << z;
        }
    }
}

// A profile whose requirements are removed while the loader reads it is not sent
TEST_F(ZarrRegionSpectralProfilesTest, AProfileNotWantedWhenTheReadEndsIsNotSent) {
    const int region_id = AddRegion(CARTA::RECTANGLE, {Message::Point(2, 2), Message::Point(3, 3)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::Mean}));
    _loader->after_read = [&]() { _handler.SetSpectralRequirements(region_id, 0, _frame, {}); };
    EXPECT_TRUE(Fill(region_id).empty());
}

// The read of a point stops once the point's profile is not wanted, and nothing is sent
TEST_F(ZarrRegionSpectralProfilesTest, APointReadStopsOnceNotWanted) {
    const int region_id = AddRegion(CARTA::POINT, {Message::Point(2, 2)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::Mean}));
    bool answer = true;
    _loader->after_cursor_read = [&](const FileLoader::SpectralReadProgress& progress) {
        _handler.SetSpectralRequirements(region_id, 0, _frame, {});
        answer = progress(1, 2);
        return answer;
    };
    EXPECT_TRUE(Fill(region_id).empty());
    EXPECT_FALSE(answer);
}

// A slow read of a point sends the channels read so far, before the whole profile
TEST_F(ZarrRegionSpectralProfilesTest, ASlowPointReadSendsPartialProfiles) {
    const int region_id = AddRegion(CARTA::POINT, {Message::Point(2, 2)});
    ASSERT_TRUE(Require(region_id, {CARTA::StatsType::NumPixels, CARTA::StatsType::NanCount, CARTA::StatsType::Mean}));
    _loader->after_cursor_read = [&](const FileLoader::SpectralReadProgress& progress) {
        std::this_thread::sleep_for(std::chrono::milliseconds(TARGET_PARTIAL_REGION_TIME + 100));
        return progress(1, 2);
    };
    const auto messages = Fill(region_id);
    ASSERT_EQ(messages.size(), 2);
    EXPECT_EQ(messages.front().progress(), 0.5f);
    EXPECT_EQ(messages.back().progress(), 1.0f);
    EXPECT_EQ(Values(messages, CARTA::StatsType::Mean), kPixel);

    // In the partial profile, the channel not read yet is NaN for every statistic
    const auto partial_pixels = Values(messages.front(), CARTA::StatsType::NumPixels);
    const auto partial_nans = Values(messages.front(), CARTA::StatsType::NanCount);
    const auto partial_mean = Values(messages.front(), CARTA::StatsType::Mean);
    ASSERT_EQ(partial_pixels.size(), 2);
    ASSERT_EQ(partial_nans.size(), 2);
    ASSERT_EQ(partial_mean.size(), 2);
    EXPECT_EQ(partial_pixels[0], 1.0);
    EXPECT_EQ(partial_nans[0], 0.0);
    EXPECT_EQ(partial_mean[0], kPixel[0]);
    EXPECT_TRUE(std::isnan(partial_pixels[1])) << partial_pixels[1];
    EXPECT_TRUE(std::isnan(partial_nans[1])) << partial_nans[1];
    EXPECT_TRUE(std::isnan(partial_mean[1])) << partial_mean[1];
}

// The loader frees the profiles of a removed region, and of all regions
TEST_F(ZarrRegionSpectralProfilesTest, RemovingARegionFreesItsProfiles) {
    std::vector<int> regions;
    for (int i = 0; i < 3; ++i) {
        const int region_id = AddRegion(CARTA::RECTANGLE, {Message::Point(2, 2), Message::Point(3, 3)});
        ASSERT_TRUE(Require(region_id, {CARTA::StatsType::Sum, CARTA::StatsType::FluxDensity}));
        const auto messages = Fill(region_id);
        ASSERT_FALSE(messages.empty());
        EXPECT_EQ(messages.back().progress(), 1.0f);
        regions.push_back(region_id);
    }
    EXPECT_EQ(_loader->Paces(), 3);
    _handler.RemoveRegion(regions[0]);
    EXPECT_EQ(_loader->Paces(), 2);
    _handler.RemoveRegion(ALL_REGIONS);
    EXPECT_EQ(_loader->Paces(), 0);
}
