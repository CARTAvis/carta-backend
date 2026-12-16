/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <future>
#include <thread>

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

    std::vector<float> ChannelData(int z, int stokes) {
        std::vector<float> data(_dims.xy_size);
        return _loader->GetChannel(z, stokes, data.data()) ? data : std::vector<float>();
    }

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

class CacheTestSession : public Session {
public:
    static constexpr int FILE_ID = 0;

    CacheTestSession(const fs::path& image_path) : Session(nullptr, nullptr, 0, "", nullptr) {
        _frames[FILE_ID] = std::make_shared<Frame>(0, FileLoader::GetLoader(image_path), "0");
    }

    int Depth() {
        return _frames.at(FILE_ID)->Depth();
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

        std::vector<CARTA::MomentResponse> responses;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view view(message.first.data(), message.first.size());
            if (Message::GetEventHeader(view).GetType() == CARTA::EventType::MOMENT_RESPONSE) {
                responses.push_back(Message::DecodeMessage<CARTA::MomentResponse>(view));
            }
        }
        return responses;
    }
};

class ImageCacheTest : public ::testing::Test {
public:
    static bool SameValues(const std::vector<float>& a, const std::vector<float>& b) {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](float x, float y) { return (std::isnan(x) && std::isnan(y)) || x == y; });
    }

    // Damage the first chunk of channel 0 in a copy of the tiled image, so that its checksum is wrong
    static fs::path DamagedImage(hsize_t stokes) {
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
        return path;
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
        if (contours) {
            CARTA::SetContourParameters contour_parameters;
            contour_parameters.add_levels(0.0);
            frame.SetContourParameters(contour_parameters);
        }

        const int depth = frame.Depth();
        const int x(3), y(4);
        std::vector<float> values;
        std::vector<std::vector<float>> profiles;
        for (int z = 0; z < depth; ++z) {
            values.push_back(reader.ReadPointXY(x, y, z));
            profiles.push_back(reader.ReadProfileX(y, z));
        }

        std::atomic<bool> stop(false);
        std::atomic<int> num_finished(0), num_messages(0), num_failed(0), num_wrong(0);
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
                        ++num_messages;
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

        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        for (int z = 0; std::chrono::steady_clock::now() < end; z = (z + 1) % depth) {
            std::string message;
            frame.SetImageChannels(z, 0, message);
            WaitForRequest(num_finished);
        }
        stop = true;
        for (auto& thread : threads) {
            thread.join();
        }

        EXPECT_GT(num_messages, 0);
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
    int stokes;
    auto open_frame = [&]() {
        auto loader = FileLoader::GetLoader(path);
        // The session sets these from the header
        loader->SetStokesCrval(1);
        loader->SetStokesCrpix(1);
        loader->SetStokesCdelt(1);
        auto frame = std::make_unique<CacheTestFrame>(loader);
        std::string message;
        EXPECT_TRUE(frame->GetStokesTypeIndex("Plinearz", stokes));
        EXPECT_TRUE(frame->SetImageChannels(0, stokes, message));
        return frame;
    };

    Tile tile{0, 0, 0}; // the whole image, downsampled
    std::vector<float> expected, data;
    ASSERT_TRUE(open_frame()->GetTile(0, stokes, tile, expected));
    ASSERT_TRUE(std::any_of(expected.begin(), expected.end(), [](float value) { return std::isnan(value); }));

    // Compression replaces some NaN values in the data that it is given
    auto frame = open_frame();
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

    CARTA::SetRegion set_region;
    set_region.set_file_id(CacheTestSession::FILE_ID);
    set_region.set_region_id(-1);
    set_region.mutable_region_info()->set_region_type(CARTA::RegionType::RECTANGLE);
    *set_region.mutable_region_info()->add_control_points() = Message::Point(5, 5);
    *set_region.mutable_region_info()->add_control_points() = Message::Point(4, 4);
    ASSERT_TRUE(session.OnSetRegion(set_region, 1));
    CARTA::SetStatsRequirements stats_requirements;
    stats_requirements.set_file_id(CacheTestSession::FILE_ID);
    stats_requirements.set_region_id(1);
    session.OnSetStatsRequirements(stats_requirements);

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
