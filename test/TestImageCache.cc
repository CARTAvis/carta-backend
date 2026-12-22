/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <future>
#include <thread>

#include <casacore/casa/Arrays/ArrayMath.h>
#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>
#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "DataStream/Tile.h"
#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "Session/Session.h"

using namespace carta;

class CacheTestFrame : public Frame {
public:
    CacheTestFrame(std::shared_ptr<FileLoader> loader) : Frame(0, loader, "0") {}

    bool GetTile(int z, int stokes, const Tile& tile, std::vector<float>& data) {
        auto tile_data = std::make_shared<std::vector<float>>();
        int width, height;
        bool error(false);
        bool ok = GetRasterTileData(z, stokes, tile_data, tile, width, height, error);
        data = *tile_data;
        return ok;
    }

    bool IsCached(int z, int stokes) {
        return bool(_image_cache->HasChannel(z, stokes));
    }

    std::vector<float> ChannelData(int z, int stokes) {
        auto channel = GetChannel(z, stokes);
        return channel ? std::vector<float>(channel.get(), channel.get() + _dims.xy_size) : std::vector<float>();
    }

    bool GetCachedSlice(const StokesSlicer& stokes_slicer, float* data) {
        return _image_cache->GetSlice(stokes_slicer, data);
    }

    using Frame::GetChannel;

    bool InterruptLocksAreFree() {
        std::unique_lock<std::mutex> x_lock(_ignore_interrupt_X_mutex, std::try_to_lock);
        std::unique_lock<std::mutex> y_lock(_ignore_interrupt_Y_mutex, std::try_to_lock);
        return x_lock && y_lock;
    }

    // Fill the cursor profile while another request has the locks, so that it stops if the cursor has moved
    bool FillInterruptibleProfile(std::vector<CARTA::SpatialProfileData>& messages) {
        std::scoped_lock lock(_ignore_interrupt_X_mutex, _ignore_interrupt_Y_mutex);
        return std::async(std::launch::async, [&]() { return FillSpatialProfileData(messages); }).get();
    }
};

// An image of 300x3 pixels and 2 channels, which calls a function before each read. Each pixel has its index as value.
class HookedImage : public casacore::TempImage<float> {
public:
    using Hook = std::function<void(const casacore::Slicer&)>;

    HookedImage(std::shared_ptr<Hook> hook, const casacore::IPosition& image_shape = casacore::IPosition(3, 300, 3, 2))
        : TempImage<float>(image_shape, casacore::CoordinateUtil::defaultCoords3D()), _hook(hook) {
        casacore::Array<float> pixels(shape());
        casacore::indgen(pixels);
        put(pixels);
    }

    casacore::ImageInterface<float>* cloneII() const override {
        return new HookedImage(*this);
    }

    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override {
        if (*_hook) {
            (*_hook)(section);
        }
        return TempImage<float>::doGetSlice(buffer, section);
    }

private:
    std::shared_ptr<Hook> _hook;
};

class CacheTestSession : public Session {
public:
    static constexpr int FILE_ID = 0;

    CacheTestSession(const fs::path& image_path) : CacheTestSession(FileLoader::GetLoader(image_path)) {}

    CacheTestSession(std::shared_ptr<FileLoader> loader) : Session(nullptr, nullptr, 0, "", nullptr) {
        IncreaseRefCount(); // as for a connected client
        _frames[FILE_ID] = std::make_shared<Frame>(0, loader, "0");
    }

    int Depth() {
        return _frames.at(FILE_ID)->Depth();
    }

    std::shared_ptr<Frame> GetFrame() {
        return _frames.at(FILE_ID);
    }

    using Session::DeleteFrame;
    using Session::SendContourData;
    using Session::SendRegionHistogramData;
    using Session::SendRegionStatsData;
    using Session::SendSpatialProfileData;
    using Session::SendSpectralProfileData;
    using Session::SendVectorFieldData;

    // The new region has id 1
    bool SetRectangle(float center_y = 5) {
        CARTA::SetRegion set_region;
        set_region.set_file_id(FILE_ID);
        set_region.set_region_id(-1);
        set_region.mutable_region_info()->set_region_type(CARTA::RegionType::RECTANGLE);
        *set_region.mutable_region_info()->add_control_points() = Message::Point(5, center_y);
        *set_region.mutable_region_info()->add_control_points() = Message::Point(4, 4);
        bool ok = OnSetRegion(set_region, 1);
        while (GetRefCount() > 1) { // a task still sends data for the new region
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return ok;
    }

    // Set requirements of region 1 for the current channel and Stokes, without sending data
    bool SetRegionRequirements() {
        CARTA::HistogramConfig histogram_config;
        histogram_config.set_coordinate("z");
        histogram_config.set_channel(CURRENT_Z);
        histogram_config.set_num_bins(2);
        CARTA::SetStatsRequirements_StatsConfig stats_config;
        stats_config.set_coordinate("z");
        stats_config.add_stats_types(CARTA::StatsType::Mean);
        CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
        spectral_config.set_coordinate("z");
        spectral_config.add_stats_types(CARTA::StatsType::Mean);
        return _region_handler->SetHistogramRequirements(1, FILE_ID, GetFrame(), {histogram_config}) &&
               _region_handler->SetStatsRequirements(1, FILE_ID, GetFrame(), {stats_config}) &&
               _region_handler->SetSpectralRequirements(1, FILE_ID, GetFrame(), {spectral_config});
    }

    void RequestStats(const std::vector<CARTA::StatsType>& types) {
        CARTA::SetStatsRequirements requirements;
        requirements.set_file_id(FILE_ID);
        requirements.set_region_id(1);
        if (!types.empty()) {
            auto config = requirements.add_stats_configs();
            config->set_coordinate("z");
            *config->mutable_stats_types() = {types.begin(), types.end()};
        }
        OnSetStatsRequirements(requirements);
    }

    // Return the messages of one type, and remove all messages
    template <typename T>
    std::vector<T> PopMessages(CARTA::EventType type) {
        std::vector<T> messages;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view view(message.first.data(), message.first.size());
            if (Message::GetEventHeader(view).GetType() == type) {
                messages.push_back(Message::DecodeMessage<T>(view));
            }
        }
        return messages;
    }

    // Return the channel of each region statistics message, and remove all messages
    std::vector<int> PopStatsChannels() {
        std::vector<int> channels;
        for (auto& message : PopMessages<CARTA::RegionStatsData>(CARTA::EventType::REGION_STATS_DATA)) {
            channels.push_back(message.channel());
        }
        return channels;
    }

    // Return the Stokes of each message
    std::set<int> RequestContours() {
        SendContourData(FILE_ID);
        std::set<int> stokes;
        for (auto& message : PopMessages<CARTA::ContourImageData>(CARTA::EventType::CONTOUR_IMAGE_DATA)) {
            stokes.insert(message.stokes());
        }
        return stokes;
    }

    std::vector<CARTA::MomentResponse> RequestMoment(int region_id, int z_min, int z_max) {
        CARTA::MomentRequest request;
        request.set_file_id(FILE_ID);
        request.set_region_id(region_id);
        request.add_moments(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM);
        request.set_axis(CARTA::MomentAxis::SPECTRAL);
        request.set_mask(CARTA::MomentMask::None);
        request.mutable_spectral_range()->set_min(z_min);
        request.mutable_spectral_range()->set_max(z_max);
        OnMomentRequest(request, 1);

        return PopMessages<CARTA::MomentResponse>(CARTA::EventType::MOMENT_RESPONSE);
    }
};

class ImageCacheTest : public ::testing::Test {
public:
    // The image must have Stokes I, Q, U and V
    static std::unique_ptr<CacheTestFrame> OpenIquvFrame(const fs::path& path) {
        auto loader = FileLoader::GetLoader(path);
        // The session sets these from the header
        loader->SetStokesCrval(1);
        loader->SetStokesCrpix(1);
        loader->SetStokesCdelt(1);
        return std::make_unique<CacheTestFrame>(loader);
    }

    static int StokesIndex(Frame& frame, const std::string& name) {
        int stokes(-1);
        EXPECT_TRUE(frame.GetStokesTypeIndex(name + "z", stokes));
        return stokes;
    }

    static void SetChannel(Frame& frame, int z, int stokes) {
        std::string message;
        EXPECT_TRUE(frame.SetImageChannels(z, stokes, message)) << message;
    }

    static void SetChannelMap(Frame& frame, int z, int stokes, bool needs_full_channel = true) {
        std::string message;
        EXPECT_TRUE(frame.SetChannelMapChannel(z, stokes, needs_full_channel, message)) << message;
    }

    static void SetContours(Frame& frame, bool enable) {
        CARTA::SetContourParameters parameters;
        if (enable) {
            parameters.add_levels(0.0);
        }
        frame.SetContourParameters(parameters);
    }

    static bool SameValues(const std::vector<float>& a, const std::vector<float>& b) {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](float x, float y) { return (std::isnan(x) && std::isnan(y)) || x == y; });
    }

    // Damage the first chunk of channel 0 in a copy of the tiled image, so that its checksum is wrong
    static fs::path DamagedImage(hsize_t stokes, haddr_t* damaged_address = nullptr) {
        auto path = TestRoot() / "data" / "generated" / fmt::format("damaged_chunk_{}.hdf5", stokes);
        fs::copy_file(TiledIquvImage(), path, fs::copy_options::overwrite_existing);

        haddr_t chunk_address(0);
        {
            H5::H5File file(path, H5F_ACC_RDONLY);
            auto dataset = file.openDataSet("0/DATA");
            hsize_t chunk_offset[] = {stokes, 0, 0, 0};
            unsigned filter_mask;
            hsize_t chunk_bytes;
            EXPECT_GE(H5Dget_chunk_info_by_coord(dataset.getId(), chunk_offset, &filter_mask, &chunk_address, &chunk_bytes), 0);
        }
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(chunk_address);
        file.write("damaged", 7);
        EXPECT_TRUE(file.good());
        if (damaged_address) {
            *damaged_address = chunk_address;
        }
        return path;
    }

    // Run for one second, or longer on a slow machine that has not done everything yet
    static bool KeepRunning(std::chrono::steady_clock::time_point start, bool all_done) {
        auto elapsed = std::chrono::steady_clock::now() - start;
        return elapsed < std::chrono::seconds(1) || (!all_done && elapsed < std::chrono::seconds(30));
    }

    static constexpr int NUM_READERS = 4;

    // Wait until at least one request has started and finished since the call. Otherwise the readers may never get a lock.
    static void WaitForRequest(const std::atomic<int>& num_finished) {
        const int target = num_finished + NUM_READERS + 1;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (num_finished < target && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
    }

    // Each message must have the data of the channel that it names
    static void ChangeChannelDuringCursorRequests(const fs::path& image_path, DataReader& reader, bool contours) {
        CacheTestFrame frame(FileLoader::GetLoader(image_path));
        ASSERT_TRUE(frame.IsValid());
        SetContours(frame, contours);

        const int depth = frame.Depth();
        const int x(3), y(4);
        std::vector<float> values;
        std::vector<std::vector<float>> profiles;
        for (int z = 0; z < depth; ++z) {
            values.push_back(reader.ReadPointXY(x, y, z));
            profiles.push_back(reader.ReadProfileX(y, z));
        }

        const auto start = std::chrono::steady_clock::now();
        std::atomic<bool> stop(false);
        std::atomic<int> num_finished(0), num_failed(0), num_wrong(0);
        std::vector<std::atomic<bool>> seen(depth);
        std::vector<std::thread> threads;
        for (int i = 0; i < NUM_READERS; ++i) {
            threads.emplace_back([&]() {
                CARTA::SetSpatialRequirements_SpatialConfig config;
                config.set_coordinate("x");
                while (!stop) {
                    PointXy point(x, y);
                    std::vector<CARTA::SpatialProfileData> messages;
                    num_failed += !frame.FillSpatialProfileData(point, {config}, messages);
                    for (auto& message : messages) {
                        seen[message.channel()] = true;
                        const auto& bytes = message.profiles(0).raw_values_fp32();
                        std::vector<float> profile(bytes.size() / sizeof(float));
                        std::memcpy(profile.data(), bytes.data(), bytes.size());
                        num_wrong += !SameValues({message.value()}, {values[message.channel()]});
                        num_wrong += !SameValues(profile, profiles[message.channel()]);
                    }
                    ++num_finished;
                }
            });
        }

        auto change_seen = [&]() { return std::count_if(seen.begin(), seen.end(), [](auto& z_seen) { return z_seen.load(); }) > 1; };
        for (int z = 0; KeepRunning(start, change_seen()); z = (z + 1) % depth) {
            std::string message;
            frame.SetImageChannels(z, 0, message);
            WaitForRequest(num_finished);
        }
        stop = true;
        for (auto& thread : threads) {
            thread.join();
        }

        EXPECT_TRUE(change_seen());
        EXPECT_EQ(num_failed, 0);
        EXPECT_EQ(num_wrong, 0);
    }
};

TEST_F(ImageCacheTest, CursorDuringChannelChangeFits) {
    auto path = FitsImages() / "noise_3d.fits";
    FitsDataReader reader(path);
    ChangeChannelDuringCursorRequests(path, reader, false);
}

TEST_F(ImageCacheTest, CursorDuringChannelChangeTiledHdf5) {
    auto path = Hdf5Images() / "1000x1000x2_nans.hdf5";
    Hdf5DataReader reader(path);
    ChangeChannelDuringCursorRequests(path, reader, false);
}

TEST_F(ImageCacheTest, CursorDuringChannelChangeTiledHdf5WithContours) {
    auto path = Hdf5Images() / "1000x1000x2_nans.hdf5";
    Hdf5DataReader reader(path);
    ChangeChannelDuringCursorRequests(path, reader, true);
}

TEST_F(ImageCacheTest, CompressedComputedStokesTileKeepsNans) {
    auto path = TiledIquvImage();
    auto reference_frame = OpenIquvFrame(path);
    auto frame = OpenIquvFrame(path);
    int stokes = StokesIndex(*frame, "Plinear");
    SetChannel(*reference_frame, 0, stokes);
    SetChannel(*frame, 0, stokes);

    Tile tile{0, 0, 0}; // the whole image, downsampled
    std::vector<float> expected, data;
    ASSERT_TRUE(reference_frame->GetTile(0, stokes, tile, expected));
    ASSERT_TRUE(std::any_of(expected.begin(), expected.end(), [](float value) { return std::isnan(value); }));

    // Compression replaces some NaN values in the data that it is given
    CARTA::RasterTileData tile_message;
    bool error(false);
    ASSERT_TRUE(frame->FillRasterTileData(tile_message, tile, 0, stokes, CARTA::CompressionType::ZFP, 11, true, error));
    ASSERT_TRUE(frame->GetTile(0, stokes, tile, data));
    EXPECT_TRUE(SameValues(data, expected));
}

TEST_F(ImageCacheTest, FailedTileReadIsNotCached) {
    auto path = DamagedImage(0);

    CacheTestFrame frame(FileLoader::GetLoader(path));
    ASSERT_TRUE(frame.IsValid());
    Tile damaged_tile{0, 0, 2}, good_tile{2, 2, 2}; // full resolution, in different chunks
    std::vector<float> data;
    EXPECT_FALSE(frame.GetTile(0, 0, damaged_tile, data));
    EXPECT_FALSE(frame.GetTile(0, 0, damaged_tile, data));
    EXPECT_TRUE(frame.GetTile(0, 0, good_tile, data));
}

TEST_F(ImageCacheTest, MomentRequestAlwaysGetsResponse) {
    CacheTestSession session(FitsImages() / "noise_3d.fits");
    const int last(session.Depth() - 1);

    ASSERT_TRUE(session.SetRectangle());
    session.RequestStats({});

    for (int region_id : {-1, 1}) { // image and region
        // CURRENT_Z, ALL_Z, reversed and past the end
        std::vector<std::pair<int, int>> invalid_ranges = {{-1, -1}, {-2, -2}, {2, 1}, {0, last + 1}};
        for (auto [z_min, z_max] : invalid_ranges) {
            auto responses = session.RequestMoment(region_id, z_min, z_max);
            ASSERT_EQ(responses.size(), 1);
            EXPECT_FALSE(responses[0].success());
            EXPECT_FALSE(responses[0].message().empty());
            EXPECT_EQ(responses[0].open_file_acks_size(), 0);
        }

        auto responses = session.RequestMoment(region_id, 0, last);
        ASSERT_EQ(responses.size(), 1);
        EXPECT_TRUE(responses[0].success()) << responses[0].message();
        EXPECT_EQ(responses[0].open_file_acks_size(), 1);
    }
}

TEST_F(ImageCacheTest, TiledImageKeepsFullChannelOnlyWhenNeeded) {
    auto frame = OpenIquvFrame(TiledIquvImage());
    int plinear = StokesIndex(*frame, "Plinear");
    EXPECT_FALSE(frame->IsCached(0, 0));

    // Computed Stokes
    SetChannel(*frame, 1, plinear);
    EXPECT_TRUE(frame->IsCached(1, plinear));
    SetChannel(*frame, 1, 0);
    EXPECT_FALSE(frame->IsCached(1, 0));

    // Contours
    SetContours(*frame, true);
    EXPECT_TRUE(frame->IsCached(1, 0));
    SetChannel(*frame, 0, 0);
    EXPECT_TRUE(frame->IsCached(0, 0));
    std::weak_ptr<float[]> data = frame->GetChannel(0, 0);
    SetContours(*frame, false);
    EXPECT_FALSE(frame->IsCached(0, 0));
    EXPECT_TRUE(data.expired());

    // Both
    SetContours(*frame, true);
    SetChannel(*frame, 0, plinear);
    SetContours(*frame, false);
    EXPECT_TRUE(frame->IsCached(0, plinear));
}

TEST_F(ImageCacheTest, HeldChannelDataDoesNotChange) {
    for (auto& path : {FitsImages() / "noise_iquv.fits", TiledIquvImage()}) {
        auto frame = OpenIquvFrame(path);
        SetContours(*frame, true);
        auto expected = frame->ChannelData(0, 0);

        auto channel = frame->GetChannel(0, 0);
        SetChannel(*frame, 1, 0);
        EXPECT_FALSE(SameValues(frame->ChannelData(1, 0), expected));
        SetContours(*frame, false);
        SetChannel(*frame, 0, 1);
        EXPECT_TRUE(SameValues(std::vector<float>(channel.get(), channel.get() + expected.size()), expected));
    }
}

TEST_F(ImageCacheTest, ChannelMapUsesRequestedStokes) {
    auto path = FitsImages() / "noise_iquv.fits";
    FitsDataReader reader(path);
    auto frame = OpenIquvFrame(path);
    SetChannel(*frame, 0, 1);
    SetChannelMap(*frame, 2, 1);
    EXPECT_EQ(frame->CurrentZ(), 0);
    EXPECT_TRUE(frame->IsCached(0, 1));
    EXPECT_TRUE(frame->IsCached(2, 1));
    EXPECT_TRUE(SameValues(frame->ChannelData(2, 1), reader.ReadXY(2, 1)));

    // The next channel map channel replaces the previous one, so at most two channels are in memory
    SetChannelMap(*frame, 3, 0);
    EXPECT_EQ(frame->CurrentStokes(), 1);
    EXPECT_FALSE(frame->IsCached(2, 1));
    EXPECT_TRUE(SameValues(frame->ChannelData(3, 0), reader.ReadXY(3, 0)));
}

TEST_F(ImageCacheTest, ChannelMapAtFullResolutionKeepsNoChannel) {
    auto frame = OpenIquvFrame(FitsImages() / "noise_iquv.fits");
    SetChannelMap(*frame, 2, 0);
    EXPECT_TRUE(frame->IsCached(2, 0));

    SetChannelMap(*frame, 3, 0, false);
    EXPECT_FALSE(frame->IsCached(2, 0));
    EXPECT_FALSE(frame->IsCached(3, 0));
    EXPECT_TRUE(frame->IsCached(0, 0));
}

TEST_F(ImageCacheTest, ChannelMapFirstReadIsSlice) {
    auto path = FitsImages() / "noise_iquv.fits";
    FitsDataReader reader(path);
    auto frame = OpenIquvFrame(path);
    SetChannelMap(*frame, 2, 0);
    float value;
    ASSERT_TRUE(frame->GetCachedSlice(frame->GetImageSlicer(AxisRange(3), AxisRange(4), AxisRange(2), 0), &value));
    EXPECT_EQ(value, reader.ReadPointXY(3, 4, 2, 0));
}

TEST_F(ImageCacheTest, ClosedChannelMapIsReleased) {
    auto frame = OpenIquvFrame(FitsImages() / "noise_iquv.fits");
    SetChannelMap(*frame, 2, 0);
    EXPECT_TRUE(frame->IsCached(2, 0));

    // The user closes the channel map and stays on the same channel
    std::string message;
    EXPECT_FALSE(frame->SetImageChannels(0, 0, message));
    EXPECT_TRUE(message.empty());
    EXPECT_FALSE(frame->IsCached(2, 0));
    EXPECT_TRUE(frame->IsCached(0, 0));
}

TEST_F(ImageCacheTest, ChannelMapOfTiledImage) {
    auto path = TiledIquvImage();
    auto frame = OpenIquvFrame(path);
    auto other_frame = OpenIquvFrame(path);

    for (int stokes : {0, StokesIndex(*frame, "Plinear")}) {
        std::string message;
        frame->SetImageChannels(0, stokes, message);
        const std::vector<Tile> tiles = {Tile{0, 0, 2}, Tile{0, 0, 0}}; // full resolution and downsampled
        // This image has no mipmaps, so only the downsampled tile needs the full channel
        EXPECT_FALSE(frame->TilesNeedFullChannel(stokes, {tiles[0]}));
        EXPECT_TRUE(frame->TilesNeedFullChannel(stokes, tiles));
        SetChannelMap(*frame, 1, stokes, frame->TilesNeedFullChannel(stokes, tiles));
        EXPECT_TRUE(frame->IsCached(1, stokes));
        SetChannel(*other_frame, 1, stokes);

        for (auto tile : tiles) {
            std::vector<float> data, expected;
            ASSERT_TRUE(frame->GetTile(1, stokes, tile, data) && other_frame->GetTile(1, stokes, tile, expected));
            EXPECT_TRUE(SameValues(data, expected));
        }
    }
}

// Tiles and channel data must be those of the channel that was requested
TEST_F(ImageCacheTest, RequestsDuringChannelChange) {
    for (auto& path : {FitsImages() / "noise_iquv.fits", TiledIquvImage()}) {
        auto frame = OpenIquvFrame(path);
        auto reference_frame = OpenIquvFrame(path);
        std::vector<ImageChannel> channels;
        for (int stokes : {0, StokesIndex(*frame, "Plinear"), StokesIndex(*frame, "Ptotal")}) {
            channels.push_back({0, stokes});
            channels.push_back({1, stokes});
        }
        std::map<std::pair<int, int>, std::vector<float>> expected_tiles, expected_channels;
        for (auto [z, stokes] : channels) {
            ASSERT_TRUE(reference_frame->GetTile(z, stokes, {0, 0, 0}, expected_tiles[{z, stokes}]));
            expected_channels[{z, stokes}] = reference_frame->ChannelData(z, stokes);
        }

        const auto start = std::chrono::steady_clock::now();
        std::atomic<bool> stop(false);
        std::atomic<int> num_finished(0), num_wrong(0);
        std::map<std::pair<int, int>, std::atomic<bool>> seen;
        for (auto [z, stokes] : channels) {
            seen[{z, stokes}] = false;
        }
        std::vector<std::thread> threads;
        for (int i = 0; i < NUM_READERS; ++i) {
            threads.emplace_back([&]() {
                while (!stop) {
                    auto [z, stokes] = frame->CurrentChannel();
                    std::vector<float> tile;
                    num_wrong += !frame->GetTile(z, stokes, {0, 0, 0}, tile) || !SameValues(tile, expected_tiles.at({z, stokes}));
                    num_wrong += !SameValues(frame->ChannelData(z, stokes), expected_channels.at({z, stokes}));
                    seen.at({z, stokes}) = true;
                    ++num_finished;
                }
            });
        }

        auto change_seen = [&]() { return std::count_if(seen.begin(), seen.end(), [](auto& entry) { return entry.second.load(); }) > 1; };
        for (int i = 0; KeepRunning(start, change_seen()); ++i) {
            auto [z, stokes] = channels[(i * 5 + 1) % channels.size()];
            std::string message;
            frame->SetImageChannels(z, stokes, message);
            SetContours(*frame, i % 3 == 0);
            if (i % 4 == 0) {
                SetChannelMap(*frame, 1 - z, stokes);
            }
            WaitForRequest(num_finished);
        }
        stop = true;
        for (auto& thread : threads) {
            thread.join();
        }
        EXPECT_TRUE(change_seen());
        EXPECT_EQ(num_wrong, 0);
    }
}

TEST_F(ImageCacheTest, TileOutsideImage) {
    CacheTestFrame frame(FileLoader::GetLoader(TiledIquvImage()));
    ASSERT_TRUE(frame.IsValid());
    std::vector<float> data;
    EXPECT_TRUE(frame.GetTile(0, 0, Tile{2, 2, 2}, data));
    for (auto& tile : {Tile{3, 0, 2}, Tile{0, 3, 2}, Tile{-1, 0, 2}}) {
        EXPECT_FALSE(frame.GetTile(0, 0, tile, data)) << tile.x << ", " << tile.y;
    }
}

TEST_F(ImageCacheTest, CursorSkipsStokesThatCannotBeRead) {
    auto loader = FileLoader::GetLoader(DamagedImage(1));
    loader->SetStokesCrval(1);
    loader->SetStokesCrpix(1);
    loader->SetStokesCdelt(1);
    CacheTestFrame frame(loader);
    ASSERT_TRUE(frame.IsValid());

    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> configs(2);
    configs[0].set_coordinate("Ix");
    configs[1].set_coordinate("Qx");
    PointXy point(3, 4);
    std::vector<CARTA::SpatialProfileData> messages;
    EXPECT_TRUE(frame.FillSpatialProfileData(point, configs, messages));
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0].stokes(), 0);
}

TEST_F(ImageCacheTest, CursorMovesDuringProfile) {
    CacheTestFrame frame(FileLoader::GetLoader(FitsImages() / "noise_3d.fits"));
    ASSERT_TRUE(frame.IsValid());
    frame.SetCursor(1, 2);

    std::atomic<bool> stop(false);
    std::thread mover([&]() {
        while (!stop) {
            frame.SetCursor(8, 7);
            frame.SetCursor(1, 2);
        }
    });

    int num_wrong(0);
    for (int i = 0; i < 100000; ++i) {
        std::vector<CARTA::SpatialProfileData> messages;
        ASSERT_TRUE(frame.FillSpatialProfileData(messages));
        std::pair<int, int> position(messages[0].x(), messages[0].y());
        num_wrong += position != std::make_pair(1, 2) && position != std::make_pair(8, 7);
    }
    stop = true;
    mover.join();
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(ImageCacheTest, ProfileReleasesInterruptLocks) {
    CacheTestFrame frame(FileLoader::GetLoader(TiledIquvImage()));
    ASSERT_TRUE(frame.IsValid());
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> configs(2);
    configs[0].set_coordinate("x");
    configs[1].set_coordinate("y");
    PointXy point(3, 4);
    std::vector<CARTA::SpatialProfileData> messages;
    ASSERT_TRUE(frame.FillSpatialProfileData(point, configs, messages));
    std::thread([&]() { EXPECT_TRUE(frame.InterruptLocksAreFree()); }).join();
}

TEST_F(ImageCacheTest, CursorNearChunkEdgeHasNotMoved) {
    CacheTestFrame frame(FileLoader::GetLoader(TiledIquvImage()));
    ASSERT_TRUE(frame.IsValid());
    std::vector<CARTA::SetSpatialRequirements_SpatialConfig> configs(2);
    configs[0].set_coordinate("x");
    configs[1].set_coordinate("y");
    frame.SetSpatialRequirements(configs);
    frame.SetCursor(511.7, 511.7); // pixel 512 is in the next chunk

    std::vector<CARTA::SpatialProfileData> messages;
    ASSERT_TRUE(frame.FillInterruptibleProfile(messages));
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0].profiles_size(), 2);
}

TEST_F(ImageCacheTest, CloseCheckDoesNotWaitForBusyImage) {
    auto loader = FileLoader::GetLoader(FitsImages() / "noise_3d.fits");
    CacheTestFrame frame(loader);
    ASSERT_TRUE(frame.IsValid());

    auto image_lock = loader->GetImageLock();
    auto check = std::async(std::launch::async, [&]() {
        frame.CloseCachedImage(loader->GetFileName());
        loader->ImageUpdated();
    });
    EXPECT_EQ(check.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    image_lock.unlock();
}

TEST_F(ImageCacheTest, SaveEverySecondStokes) {
    auto open_frame = [](const fs::path& path) { return std::make_unique<CacheTestFrame>(FileLoader::GetLoader(path)); };
    auto frame = open_frame(FitsImages() / "noise_iquv.fits");
    ASSERT_TRUE(frame->IsValid());

    CARTA::SaveFile request;
    request.set_output_file_directory("data/generated");
    request.set_output_file_name("every_second_stokes.fits");
    request.set_output_file_type(CARTA::FileType::FITS);
    request.set_keep_degenerate(true);
    request.set_overwrite(true);
    request.set_rest_freq(NAN);
    for (int channel : {0, (int)frame->Depth() - 1, 1}) {
        request.add_channels(channel);
    }
    for (int stokes : {0, 2, 2}) {
        request.add_stokes(stokes);
    }
    CARTA::SaveFileAck response;
    frame->SaveFile(TestRoot().string(), request, response, nullptr);
    ASSERT_TRUE(response.success()) << response.message();

    auto saved = open_frame(TestRoot() / "data" / "generated" / "every_second_stokes.fits");
    ASSERT_TRUE(saved->IsValid());
    ASSERT_EQ(saved->NumStokes(), 2);
    EXPECT_TRUE(SameValues(saved->ChannelData(1, 0), frame->ChannelData(1, 0)));
    EXPECT_TRUE(SameValues(saved->ChannelData(1, 1), frame->ChannelData(1, 2)));
}

TEST_F(ImageCacheTest, FailedChannelChangeKeepsPreviousChannel) {
    // The image has no Stokes Q and U
    const int plinear = carta::Stokes::Get("Plinear");
    CacheTestFrame frame(FileLoader::GetLoader(FitsImages() / "noise_3d.fits"));
    ASSERT_TRUE(frame.IsValid());
    auto expected = frame.ChannelData(0, 0);

    for (int i = 0; i < 2; ++i) {
        std::string message;
        EXPECT_FALSE(frame.SetImageChannels(1, plinear, message));
        EXPECT_FALSE(message.empty());
        EXPECT_EQ(frame.CurrentZ(), 0);
        EXPECT_EQ(frame.CurrentStokes(), 0);
        EXPECT_TRUE(frame.IsCached(0, 0));
        EXPECT_TRUE(SameValues(frame.ChannelData(0, 0), expected));
    }
}

TEST_F(ImageCacheTest, CachedSliceKeepsStride) {
    auto frame = OpenIquvFrame(FitsImages() / "noise_iquv.fits");
    auto slicer = frame->GetImageSlicer(AxisRange(0), 0);
    auto& section = slicer.slicer;
    slicer.slicer = casacore::Slicer(section.start(), section.end(), casacore::IPosition(4, 2, 1, 1, 1), casacore::Slicer::endIsLast);

    auto channel = frame->ChannelData(0, 0);
    std::vector<float> expected;
    for (size_t i = 0; i < channel.size(); i += 2) { // the width is even
        expected.push_back(channel[i]);
    }
    std::vector<float> data(channel.size());
    ASSERT_TRUE(frame->GetCachedSlice(slicer, data.data()));
    data.resize(expected.size());
    EXPECT_TRUE(SameValues(data, expected));
}

TEST_F(ImageCacheTest, ContoursHaveOneStokes) {
    CacheTestSession session(TiledIquvImage());
    auto frame = session.GetFrame();
    CARTA::SetContourParameters parameters;
    for (double level : {-0.5, 0.5}) {
        parameters.add_levels(level);
    }
    parameters.set_contour_chunk_size(2000);
    parameters.set_smoothing_factor(1);
    parameters.set_decimation_factor(4);
    frame->SetContourParameters(parameters);

    for (int i = 0; i < 6; ++i) {
        std::string message;
        frame->SetImageChannels(0, 0, message);
        auto stokes = std::async(std::launch::async, [&]() { return session.RequestContours(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(1 + i));
        frame->SetImageChannels(0, 1, message);
        ASSERT_EQ(stokes.get().size(), 1);
    }
}

// The current Stokes of a profile without a Stokes name must belong to the same channel change as z
TEST_F(ImageCacheTest, CursorDuringStokesChange) {
    auto frame = OpenIquvFrame(FitsImages() / "noise_iquv.fits");
    const auto start = std::chrono::steady_clock::now();
    std::atomic<bool> stop(false), seen_first(false), seen_second(false);
    std::atomic<int> num_finished(0), num_wrong(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < NUM_READERS; ++i) {
        threads.emplace_back([&]() {
            CARTA::SetSpatialRequirements_SpatialConfig config;
            config.set_coordinate("x");
            while (!stop) {
                std::vector<CARTA::SpatialProfileData> messages;
                frame->FillSpatialProfileData(PointXy(3, 4), {config}, messages);
                for (auto& message : messages) {
                    bool first(message.channel() == 0 && message.stokes() == 0), second(message.channel() == 1 && message.stokes() == 1);
                    seen_first = seen_first || first;
                    seen_second = seen_second || second;
                    num_wrong += !first && !second;
                }
                ++num_finished;
            }
        });
    }
    for (int i = 0; KeepRunning(start, seen_first && seen_second); ++i) {
        std::string message;
        frame->SetImageChannels(i % 2, i % 2, message);
        WaitForRequest(num_finished);
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_TRUE(seen_first && seen_second);
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(ImageCacheTest, DeletedFileDoesNotThrow) {
    auto path = TestRoot() / "data" / "generated" / "deleted.fits";
    fs::copy_file(FitsImages() / "noise_3d.fits", path, fs::copy_options::overwrite_existing);
    auto loader = FileLoader::GetLoader(path);
    CacheTestFrame frame(loader);
    ASSERT_TRUE(frame.IsValid());
    fs::remove(path);
    EXPECT_NO_THROW(frame.ChannelData(1, 0));
    EXPECT_NO_THROW(loader->CloseImageIfUpdated());
}

TEST_F(ImageCacheTest, FailedChannelLoadKeepsPreviousChannel) {
    CacheTestFrame frame(FileLoader::GetLoader(DamagedImage(0)));
    ASSERT_TRUE(frame.IsValid());
    SetChannel(frame, 1, 0);
    SetContours(frame, true); // the full channel is loaded when the channel is set
    auto expected = frame.ChannelData(1, 0);

    std::string message;
    EXPECT_FALSE(frame.SetImageChannels(0, 0, message));
    EXPECT_FALSE(message.empty());
    EXPECT_EQ(frame.CurrentZ(), 1);
    EXPECT_TRUE(frame.IsCached(1, 0));
    EXPECT_TRUE(SameValues(frame.ChannelData(1, 0), expected));
}

TEST_F(ImageCacheTest, FailedChannelLoadSendsRegionDataAgain) {
    CacheTestSession session(DamagedImage(0));
    SetChannel(*session.GetFrame(), 1, 0);
    SetContours(*session.GetFrame(), true); // the full channel is loaded when the channel is set
    ASSERT_TRUE(session.SetRectangle());
    session.RequestStats({CARTA::StatsType::Mean});
    EXPECT_EQ(session.PopStatsChannels(), std::vector<int>({1}));

    session.OnSetImageChannels(Message::SetImageChannels(CacheTestSession::FILE_ID, 0, 0));
    EXPECT_EQ(session.GetFrame()->CurrentZ(), 1);
    EXPECT_EQ(session.PopStatsChannels(), std::vector<int>({1}));
}

TEST_F(ImageCacheTest, SameChannelIsLoadedAgainAfterFailure) {
    haddr_t address;
    auto path = DamagedImage(0, &address);
    CacheTestFrame frame(FileLoader::GetLoader(path));
    ASSERT_TRUE(frame.IsValid());
    SetContours(frame, true);
    ASSERT_FALSE(frame.IsCached(0, 0));
    std::string message;
    EXPECT_FALSE(frame.SetImageChannels(0, 0, message));
    EXPECT_FALSE(message.empty());

    // Repair the file
    std::vector<char> bytes(7);
    std::ifstream(TiledIquvImage(), std::ios::binary).seekg(address).read(bytes.data(), bytes.size());
    std::fstream(path, std::ios::in | std::ios::out | std::ios::binary).seekp(address).write(bytes.data(), bytes.size());

    message.clear();
    EXPECT_FALSE(frame.SetImageChannels(0, 0, message)); // the channel has not changed
    EXPECT_TRUE(message.empty());
    EXPECT_TRUE(frame.IsCached(0, 0));
}

TEST_F(ImageCacheTest, NoMemoryWhileReadingIsReported) {
    auto hook = std::make_shared<HookedImage::Hook>();
    CacheTestFrame frame(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
    ASSERT_TRUE(frame.IsValid());
    *hook = [](const casacore::Slicer& section) {
        if (section.start()(2) == 1) {
            throw std::bad_alloc();
        }
    };
    std::string message;
    EXPECT_NO_THROW(EXPECT_FALSE(frame.SetImageChannels(1, 0, message)));
    EXPECT_FALSE(message.empty());
    EXPECT_EQ(frame.CurrentZ(), 0);
    EXPECT_TRUE(frame.IsCached(0, 0));
}

TEST_F(ImageCacheTest, RequestWaitsForChannelChange) {
    for (bool load_ok : {false, true}) {
        auto hook = std::make_shared<HookedImage::Hook>();
        CacheTestFrame frame(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
        ASSERT_TRUE(frame.IsValid());

        std::promise<void> loading, finish;
        *hook = [&](const casacore::Slicer& section) {
            if (section.start()(2) == 1) {
                loading.set_value();
                finish.get_future().wait();
                if (!load_ok) {
                    throw casacore::AipsError("Cannot read the channel");
                }
            }
        };
        std::string message;
        auto change = std::async(std::launch::async, [&]() { return frame.SetImageChannels(1, 0, message); });
        loading.get_future().wait();

        auto current_z = std::async(std::launch::async, [&]() { return frame.CurrentZ(); });
        EXPECT_EQ(current_z.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
        EXPECT_EQ(frame.RequestedChannel().z, 1); // tiles do not wait

        finish.set_value();
        EXPECT_EQ(change.get(), load_ok);
        EXPECT_EQ(current_z.get(), load_ok ? 1 : 0);
    }
}

TEST_F(ImageCacheTest, CloseFileWhileRequestWaitsForChannel) {
    constexpr int FILE_ID = CacheTestSession::FILE_ID;
    // Each request returns whether it sent data, except for the vector field, which returns whether there was no error
    std::vector<std::pair<std::function<bool(CacheTestSession&)>, bool>> requests = {
        {[](auto& session) { return session.SendSpectralProfileData(FILE_ID, CURSOR_REGION_ID); }, false},
        {[](auto& session) { return session.SendSpatialProfileData(FILE_ID, CURSOR_REGION_ID); }, false},
        {[](auto& session) { return session.SendRegionHistogramData(FILE_ID, IMAGE_REGION_ID, true); }, false},
        {[](auto& session) { return session.SendRegionStatsData(FILE_ID, IMAGE_REGION_ID); }, false},
        {[](auto& session) { return session.SendSpectralProfileData(FILE_ID, 1); }, false},
        {[](auto& session) { return session.SendRegionHistogramData(FILE_ID, 1); }, false},
        {[](auto& session) { return session.SendRegionStatsData(FILE_ID, 1); }, false},
        {[](auto& session) { return session.SendContourData(FILE_ID); }, false},
        {[](auto& session) { return session.SendVectorFieldData(FILE_ID); }, true},
    };
    for (auto& [send, expected] : requests) {
        auto hook = std::make_shared<HookedImage::Hook>();
        CacheTestSession session(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
        auto frame = session.GetFrame();
        frame->SetCursor(1, 1);
        CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
        spectral_config.set_coordinate("z");
        ASSERT_TRUE(frame->SetSpectralRequirements(CURSOR_REGION_ID, {spectral_config}));
        CARTA::SetStatsRequirements_StatsConfig stats_config;
        stats_config.add_stats_types(CARTA::StatsType::Mean);
        ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {stats_config}));
        ASSERT_TRUE(session.SetRectangle(1));
        ASSERT_TRUE(session.SetRegionRequirements());

        std::promise<void> loading, finish;
        std::atomic<bool> first(true);
        *hook = [&](const casacore::Slicer& section) {
            if (section.start()(2) == 1 && first.exchange(false)) {
                loading.set_value();
                finish.get_future().wait();
            }
        };
        std::string message;
        auto change = std::async(std::launch::async, [&]() { return frame->SetImageChannels(1, 0, message); });
        loading.get_future().wait();

        const auto num_owners = frame.use_count();
        auto request = std::async(std::launch::async, [&, &send = send]() { return send(session); });
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (frame.use_count() == num_owners && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        EXPECT_EQ(frame.use_count(), num_owners + 1); // the request keeps the frame

        // Closing the file does not wait for the channel
        auto close = std::async(std::launch::async, [&]() { session.DeleteFrame(FILE_ID); });
        EXPECT_EQ(close.wait_for(std::chrono::seconds(10)), std::future_status::ready);
        finish.set_value();
        EXPECT_TRUE(change.get());
        EXPECT_EQ(request.get(), expected);
    }
}

TEST_F(ImageCacheTest, TileOfAnotherChannelReadsOnlyTheTile) {
    auto hook = std::make_shared<HookedImage::Hook>();
    CacheTestFrame frame(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
    ASSERT_TRUE(frame.IsValid());
    size_t num_pixels(0);
    *hook = [&](const casacore::Slicer& section) { num_pixels += section.length().product(); };
    std::vector<float> data, expected;
    for (int y = 0; y < 3; ++y) {
        for (int x = 256; x < 300; ++x) {
            expected.push_back(x + 300 * (y + 3)); // channel 1
        }
    }
    ASSERT_TRUE(frame.GetTile(1, 0, {1, 0, 1}, data));
    EXPECT_EQ(num_pixels, expected.size());
    EXPECT_TRUE(SameValues(data, expected));
}

TEST_F(ImageCacheTest, TileWaitsForChannelChange) {
    for (bool load_ok : {false, true}) {
        auto hook = std::make_shared<HookedImage::Hook>();
        CacheTestFrame frame(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
        ASSERT_TRUE(frame.IsValid());

        std::promise<void> loading, finish;
        std::atomic<int> num_reads(0);
        *hook = [&](const casacore::Slicer& section) {
            if (section.start()(2) == 1 && ++num_reads == 1) {
                loading.set_value();
                finish.get_future().wait();
                if (!load_ok) {
                    throw casacore::AipsError("Cannot read the channel");
                }
            }
        };
        std::string message;
        auto change = std::async(std::launch::async, [&]() { return frame.SetImageChannels(1, 0, message); });
        loading.get_future().wait();

        CARTA::RasterTileData tile_data;
        auto tile = std::async(std::launch::async, [&]() {
            bool error(false);
            return frame.FillRasterTileData(tile_data, {0, 0, 1}, 1, 0, CARTA::CompressionType::NONE, 0, true, error);
        });
        EXPECT_EQ(tile.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
        finish.set_value();
        EXPECT_EQ(change.get(), load_ok);
        EXPECT_EQ(tile.get(), load_ok);
        EXPECT_EQ(num_reads, 1); // the tile does not read the channel again
    }
}

TEST_F(ImageCacheTest, CloseFileDuringChannelMap) {
    auto image =
        std::make_shared<casacore::TempImage<float>>(casacore::IPosition(3, 10, 10, 20), casacore::CoordinateUtil::defaultCoords3D());
    image->set(1.0);
    CacheTestSession session(FileLoader::GetLoader(image, "channel_map"));

    // A channel map requests the tiles of one channel that is not the current channel
    CARTA::SetImageChannels message;
    message.set_file_id(CacheTestSession::FILE_ID);
    message.set_channel(5);
    message.set_channel_map_enabled(true);
    message.mutable_required_tiles()->set_file_id(CacheTestSession::FILE_ID);
    message.mutable_required_tiles()->add_tiles(0);
    auto send = std::async(std::launch::async, [&]() { session.OnSetImageChannels(message, 1); });
    auto close = std::async(std::launch::async, [&]() { session.DeleteFrame(CacheTestSession::FILE_ID); });
    EXPECT_EQ(close.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_EQ(send.wait_for(std::chrono::seconds(10)), std::future_status::ready);
}

TEST_F(ImageCacheTest, ChannelMapReadsChannelOnceForDownsampledTiles) {
    auto hook = std::make_shared<HookedImage::Hook>();
    auto image = std::make_shared<HookedImage>(hook, casacore::IPosition(3, 1100, 1100, 2));
    CacheTestSession session(FileLoader::GetLoader(image, "hooked"));
    auto frame = session.GetFrame();
    std::atomic<int> num_reads(0), num_channel_reads(0);
    *hook = [&](const casacore::Slicer& section) {
        if (section.start()(2) == 1) {
            ++num_reads;
            num_channel_reads += section.length()(0) == 1100 && section.length()(1) == 1100;
        }
    };

    // Four downsampled tiles of a channel that is not the current one, from an image without mipmaps
    CARTA::SetImageChannels message;
    message.set_file_id(CacheTestSession::FILE_ID);
    message.set_channel(1);
    message.set_channel_map_enabled(true);
    message.mutable_required_tiles()->set_file_id(CacheTestSession::FILE_ID);
    for (int x : {0, 1}) {
        for (int y : {0, 1}) {
            message.mutable_required_tiles()->add_tiles(Tile::Encode(x, y, 1));
        }
    }
    EXPECT_EQ(session.OnSetImageChannels(message, 1).status, CARTA::ChannelMapFlowControl::COMPLETED);
    EXPECT_EQ(num_reads, 1);
    EXPECT_EQ(num_channel_reads, 1);
    EXPECT_EQ(frame->CurrentZ(), 0);

    // Full-resolution tiles read only their own area, and the channel map keeps no channel
    num_reads = 0;
    num_channel_reads = 0;
    message.mutable_required_tiles()->clear_tiles();
    message.mutable_required_tiles()->add_tiles(Tile::Encode(0, 0, 3));
    EXPECT_EQ(session.OnSetImageChannels(message, 2).status, CARTA::ChannelMapFlowControl::COMPLETED);
    EXPECT_EQ(num_reads, 1);
    EXPECT_EQ(num_channel_reads, 0);
}

TEST_F(ImageCacheTest, ImageStatsForMoreTypes) {
    auto hook = std::make_shared<HookedImage::Hook>();
    CacheTestFrame frame(FileLoader::GetLoader(std::make_shared<HookedImage>(hook), "hooked"));
    ASSERT_TRUE(frame.IsValid());
    int num_reads(0);
    *hook = [&](const casacore::Slicer& section) { ++num_reads; };
    auto request = [&](const std::vector<CARTA::StatsType>& types) {
        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate("z");
        for (auto type : types) {
            config.add_stats_types(type);
        }
        frame.SetStatsRequirements(IMAGE_REGION_ID, {config});
        std::vector<double> values;
        EXPECT_TRUE(frame.FillRegionStatsData(
            [&](CARTA::RegionStatsData data) {
                for (const auto& statistic : data.statistics()) {
                    values.push_back(statistic.value());
                }
            },
            IMAGE_REGION_ID, 0));
        return values;
    };

    EXPECT_EQ(request({CARTA::StatsType::Mean}), std::vector<double>({449.5}));
    EXPECT_EQ(request({CARTA::StatsType::Max, CARTA::StatsType::NumPixels}), std::vector<double>({899.0, 900.0}));
    EXPECT_GT(num_reads, 0);

    // The cache has the types of both requests
    num_reads = 0;
    EXPECT_EQ(
        request({CARTA::StatsType::Mean, CARTA::StatsType::Max, CARTA::StatsType::NumPixels}), std::vector<double>({449.5, 899.0, 900.0}));
    EXPECT_EQ(num_reads, 0);
}

TEST_F(ImageCacheTest, ImageHistogramKeepsChannelUntilItChanges) {
    auto frame = OpenIquvFrame(TiledIquvImage());
    auto request = [&](int num_bins) {
        CARTA::HistogramConfig config;
        config.set_coordinate("z");
        config.set_channel(CURRENT_Z);
        config.set_num_bins(num_bins);
        frame->SetHistogramRequirements(IMAGE_REGION_ID, {config});
        return frame->FillRegionHistogramData([](CARTA::RegionHistogramData data) {}, IMAGE_REGION_ID, 0, false);
    };

    ASSERT_TRUE(request(10));
    std::weak_ptr<float[]> data = frame->GetChannel(0, 0);
    EXPECT_TRUE(frame->IsCached(0, 0));
    // Selecting the same channel again keeps it
    std::string message;
    EXPECT_FALSE(frame->SetImageChannels(0, 0, message));
    EXPECT_TRUE(message.empty());
    EXPECT_TRUE(frame->IsCached(0, 0));
    ASSERT_TRUE(request(20));
    EXPECT_FALSE(data.expired()); // not read again

    SetChannel(*frame, 1, 0);
    EXPECT_FALSE(frame->IsCached(1, 0));
    EXPECT_TRUE(data.expired());

    // The basic statistics of channel 0 are known, but the channel is read again
    SetChannel(*frame, 0, 0);
    ASSERT_TRUE(request(30));
    EXPECT_TRUE(frame->IsCached(0, 0));
}

TEST_F(ImageCacheTest, SimultaneousHistogramAndStatsRequests) {
    constexpr int depth(200);
    auto image =
        std::make_shared<casacore::TempImage<float>>(casacore::IPosition(3, 8, 8, depth), casacore::CoordinateUtil::defaultCoords3D());
    image->set(1.0);
    CacheTestFrame frame(FileLoader::GetLoader(image, "histograms"));
    CARTA::SetStatsRequirements_StatsConfig stats;
    stats.set_coordinate("z");
    stats.add_stats_types(CARTA::StatsType::Sum);

    std::atomic<bool> done(false);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&, i]() {
            while (!done) {
                CARTA::HistogramConfig config;
                config.set_coordinate("z");
                config.set_channel(CURRENT_Z);
                config.set_num_bins(10 + i);
                frame.SetHistogramRequirements(IMAGE_REGION_ID, {config});
                frame.SetStatsRequirements(IMAGE_REGION_ID, {stats});
                EXPECT_TRUE(frame.FillRegionHistogramData([](CARTA::RegionHistogramData data) {}, IMAGE_REGION_ID, 0, true));
                EXPECT_TRUE(frame.FillRegionStatsData([](CARTA::RegionStatsData data) {}, IMAGE_REGION_ID, 0));
            }
        });
    }
    for (int z = 1; z < depth; ++z) {
        SetChannel(frame, z, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    done = true;
    for (auto& thread : threads) {
        thread.join();
    }
}
