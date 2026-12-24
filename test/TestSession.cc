/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <algorithm>
#include <atomic>

#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "DataStream/Tile.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Hdf5Loader.h"
#include "Session/OnMessageTask.h"
#include "Session/Session.h"

using namespace carta;

class TrackingHdf5Loader : public Hdf5Loader {
public:
    explicit TrackingHdf5Loader(const std::string& filename) : Hdf5Loader(filename) {}

    bool GetDownsampledRasterData(std::vector<float>& data, int z, int stokes, CARTA::ImageBounds& bounds, int mip) override {
        bool loaded = Hdf5Loader::GetDownsampledRasterData(data, z, stokes, bounds, mip);
        if (loaded) {
            ++downsampled_raster_loads;
        }
        return loaded;
    }

    std::atomic_int downsampled_raster_loads{0};
};

class InspectableFrame : public Frame {
public:
    using Frame::Frame;

    bool IsCached(int z, int stokes) {
        return _image_cache->HasChannel(z, stokes);
    }
};

class ChannelMapTestSession : public Session {
public:
    struct ContourEvents {
        std::vector<std::pair<EventHeader, CARTA::ContourImageData>> data;
        std::vector<std::pair<EventHeader, CARTA::ChannelMapFlowControl>> flow_control;
    };

    ChannelMapTestSession(fs::path image = FitsImages() / "10x10x10.fits") : Session(nullptr, nullptr, 0, "", nullptr) {
        auto loader = FileLoader::GetLoader(image);
        _frames.emplace(FILE_ID, std::make_shared<InspectableFrame>(0, loader, "0"));
    }

    explicit ChannelMapTestSession(const std::shared_ptr<FileLoader>& loader) : Session(nullptr, nullptr, 0, "", nullptr) {
        _frames.emplace(FILE_ID, std::make_shared<InspectableFrame>(0, loader, "0"));
    }

    int CurrentChannel() const {
        return _frames.at(FILE_ID)->CurrentZ();
    }

    int CurrentStokes() const {
        return _frames.at(FILE_ID)->CurrentStokes();
    }

    int Depth() const {
        return _frames.at(FILE_ID)->Depth();
    }

    bool IsChannelCached(int z, int stokes) {
        return std::static_pointer_cast<InspectableFrame>(_frames.at(FILE_ID))->IsCached(z, stokes);
    }

    std::vector<EventHeader> TakeOutgoingEventHeaders() {
        std::vector<EventHeader> headers;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            headers.push_back(Message::GetEventHeader(std::string_view(message.first.data(), message.first.size())));
        }
        return headers;
    }

    std::vector<std::pair<EventHeader, CARTA::ChannelMapFlowControl>> TakeFlowControlEvents() {
        std::vector<std::pair<EventHeader, CARTA::ChannelMapFlowControl>> events;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view message_view(message.first.data(), message.first.size());
            auto header = Message::GetEventHeader(message_view);
            if (header.GetType() == CARTA::EventType::CHANNEL_MAP_FLOW_CONTROL) {
                events.emplace_back(header, Message::DecodeMessage<CARTA::ChannelMapFlowControl>(message_view));
            }
        }
        return events;
    }

    ContourEvents TakeContourEvents() {
        ContourEvents events;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view message_view(message.first.data(), message.first.size());
            auto header = Message::GetEventHeader(message_view);
            if (header.GetType() == CARTA::EventType::CONTOUR_IMAGE_DATA) {
                events.data.emplace_back(header, Message::DecodeMessage<CARTA::ContourImageData>(message_view));
            } else if (header.GetType() == CARTA::EventType::CHANNEL_MAP_FLOW_CONTROL) {
                events.flow_control.emplace_back(header, Message::DecodeMessage<CARTA::ChannelMapFlowControl>(message_view));
            }
        }
        return events;
    }

    std::vector<CARTA::RasterTileData> TakeRasterTileData() {
        std::vector<CARTA::RasterTileData> tiles;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view message_view(message.first.data(), message.first.size());
            if (Message::GetEventHeader(message_view).GetType() == CARTA::EventType::RASTER_TILE_DATA) {
                tiles.push_back(Message::DecodeMessage<CARTA::RasterTileData>(message_view));
            }
        }
        return tiles;
    }

    std::vector<CARTA::RasterTileSync> TakeRasterTileSync() {
        std::vector<CARTA::RasterTileSync> sync_messages;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            std::string_view message_view(message.first.data(), message.first.size());
            if (Message::GetEventHeader(message_view).GetType() == CARTA::EventType::RASTER_TILE_SYNC) {
                sync_messages.push_back(Message::DecodeMessage<CARTA::RasterTileSync>(message_view));
            }
        }
        return sync_messages;
    }

    void EnableContours() {
        CARTA::SetContourParameters message;
        message.set_file_id(FILE_ID);
        message.set_reference_file_id(FILE_ID);
        auto* image_bounds = message.mutable_image_bounds();
        image_bounds->set_x_max(_frames.at(FILE_ID)->Width());
        image_bounds->set_y_max(_frames.at(FILE_ID)->Height());
        message.add_levels(0.5);
        message.set_smoothing_mode(CARTA::SmoothingMode::NoSmoothing);
        message.set_smoothing_factor(1);
        message.set_decimation_factor(1);
        message.set_compression_level(0);
        message.set_contour_chunk_size(100000);
        ASSERT_TRUE(_frames.at(FILE_ID)->SetContourParameters(message));
    }

    // Run the one task that the session manager starts when several requests arrive before it runs
    void RunSetImageChannelsTask() {
        ImageChannelTaskTestAndSet(FILE_ID);
        IncreaseRefCount(); // as for a connected client, so that the task does not delete the session
        std::unique_ptr<Task> task = std::make_unique<SetImageChannelsTask>(this, FILE_ID);
        task->execute();
    }

    static constexpr int FILE_ID = 1;
};

class SessionChannelMapTest : public ::testing::Test {
protected:
    static CARTA::SetImageChannels ChannelRequest(int channel, bool with_tile, int stokes = 0) {
        CARTA::SetImageChannels message;
        message.set_file_id(ChannelMapTestSession::FILE_ID);
        message.set_channel(channel);
        message.set_stokes(stokes);
        message.set_channel_map_enabled(true);
        if (with_tile) {
            auto* required_tiles = message.mutable_required_tiles();
            required_tiles->set_file_id(ChannelMapTestSession::FILE_ID);
            required_tiles->add_tiles(Tile::Encode(0, 0, 0));
        }
        return message;
    }

    static CARTA::SetImageChannels MainViewChannelRequest(int channel) {
        auto message = ChannelRequest(channel, false);
        message.set_channel_map_enabled(false);
        return message;
    }

    static CARTA::SetContourParameters ContourRequest(int channel, int stokes = 0) {
        CARTA::SetContourParameters message;
        message.set_file_id(ChannelMapTestSession::FILE_ID);
        message.set_reference_file_id(ChannelMapTestSession::FILE_ID);
        message.add_levels(0.5);
        message.set_smoothing_mode(CARTA::SmoothingMode::NoSmoothing);
        message.set_smoothing_factor(1);
        message.set_decimation_factor(1);
        message.set_compression_level(0);
        message.set_contour_chunk_size(100000);
        message.mutable_channel_map_target()->set_channel(channel);
        message.mutable_channel_map_target()->set_stokes(stokes);
        return message;
    }
};

TEST_F(SessionChannelMapTest, SendsCorrelatedContoursOneChannelAtATime) {
    ChannelMapTestSession session;
    auto request = ContourRequest(1);

    for (const auto& request_info : {std::pair<int, uint32_t>{1, 41}, std::pair<int, uint32_t>{2, 42}}) {
        int channel = request_info.first;
        uint32_t request_id = request_info.second;
        request.mutable_channel_map_target()->set_channel(channel);
        session.OnSetContourParameters(request, false, request_id);

        auto events = session.TakeContourEvents();
        ASSERT_FALSE(events.data.empty());
        ASSERT_EQ(events.flow_control.size(), 1);
        EXPECT_TRUE(std::all_of(events.data.begin(), events.data.end(), [channel, request_id](const auto& event) {
            return event.first.request_id == request_id && event.second.channel() == channel && event.second.stokes() == 0;
        }));
        EXPECT_EQ(events.flow_control.front().first.request_id, request_id);
        EXPECT_EQ(events.flow_control.front().second.completed_channel(), channel);
        EXPECT_EQ(events.flow_control.front().second.status(), CARTA::ChannelMapFlowControl::COMPLETED);
    }

    EXPECT_EQ(session.CurrentChannel(), 0);
}

TEST_F(SessionChannelMapTest, RejectedContoursPreserveCurrentLevels) {
    ChannelMapTestSession session;
    session.EnableContours();

    for (auto request : {ContourRequest(session.Depth()), ContourRequest(1, -1), ContourRequest(1, CARTA::Plinear)}) {
        request.set_levels(0, 0.75);
        session.OnSetContourParameters(request, false, 42);
        auto events = session.TakeContourEvents();
        EXPECT_TRUE(events.data.empty());
        ASSERT_EQ(events.flow_control.size(), 1);
        EXPECT_EQ(events.flow_control.front().first.request_id, 42);
        EXPECT_EQ(events.flow_control.front().second.status(), CARTA::ChannelMapFlowControl::REJECTED);
    }

    session.OnSetImageChannels(MainViewChannelRequest(1));
    auto events = session.TakeContourEvents();
    ASSERT_FALSE(events.data.empty());
    ASSERT_GT(events.data.front().second.contour_sets_size(), 0);
    EXPECT_DOUBLE_EQ(events.data.front().second.contour_sets(0).level(), 0.5);
}

TEST_F(SessionChannelMapTest, RejectsInvalidChannelBeforeClearingContours) {
    ChannelMapTestSession session;
    session.EnableContours();
    auto request = ContourRequest(-1);
    request.clear_levels();
    session.OnSetContourParameters(request, false, 43);
    auto events = session.TakeContourEvents();
    ASSERT_EQ(events.flow_control.size(), 1);
    EXPECT_EQ(events.flow_control.front().second.status(), CARTA::ChannelMapFlowControl::REJECTED);

    session.OnSetImageChannels(MainViewChannelRequest(1));
    EXPECT_FALSE(session.TakeContourEvents().data.empty());
}

TEST_F(SessionChannelMapTest, ChannelMapChannelChangeSendsNoContours) {
    ChannelMapTestSession session;
    session.EnableContours();

    // Selecting a panel sets the current channel of the channel map. Its contours are requested one channel at a time.
    session.OnSetImageChannels(ChannelRequest(1, false));
    EXPECT_EQ(session.CurrentChannel(), 1);
    EXPECT_TRUE(session.TakeContourEvents().data.empty());

    session.OnSetImageChannels(MainViewChannelRequest(2));
    auto events = session.TakeContourEvents();
    ASSERT_FALSE(events.data.empty());
    EXPECT_TRUE(std::all_of(events.data.begin(), events.data.end(), [](const auto& event) { return event.second.channel() == 2; }));
}

TEST_F(SessionChannelMapTest, DoesNotResendUnchangedContours) {
    ChannelMapTestSession session;
    auto request = ContourRequest(0);
    request.clear_channel_map_target();

    session.OnSetContourParameters(request, false, 41);
    ASSERT_FALSE(session.TakeContourEvents().data.empty());

    session.OnSetContourParameters(request, false, 42);
    auto events = session.TakeContourEvents();
    EXPECT_TRUE(events.data.empty());
    EXPECT_TRUE(events.flow_control.empty());
}

TEST_F(SessionChannelMapTest, ReappliesUnchangedContoursAfterLeavingChannelMap) {
    ChannelMapTestSession session;
    auto request = ContourRequest(0);
    request.clear_channel_map_target();

    session.OnSetContourParameters(request, false, 41);
    ASSERT_FALSE(session.TakeContourEvents().data.empty());

    session.OnSetContourParameters(ContourRequest(1), false, 42);
    ASSERT_FALSE(session.TakeContourEvents().data.empty());

    session.OnSetContourParameters(request, false, 43);
    auto events = session.TakeContourEvents();
    EXPECT_FALSE(events.data.empty());
    EXPECT_TRUE(std::all_of(events.data.begin(), events.data.end(),
        [](const auto& event) { return event.first.request_id == 0 && event.second.channel() == 0; }));
    EXPECT_TRUE(events.flow_control.empty());

    session.OnSetContourParameters(request, false, 44);
    EXPECT_TRUE(session.TakeContourEvents().data.empty());
}

TEST_F(SessionChannelMapTest, RejectsInvalidChannelDataRequests) {
    ChannelMapTestSession session;

    for (int channel : {-1, session.Depth()}) {
        session.OnSetImageChannels(ChannelRequest(channel, true));

        auto headers = session.TakeOutgoingEventHeaders();
        ASSERT_EQ(headers.size(), 1);
        EXPECT_EQ(headers.front().GetType(), CARTA::EventType::ERROR_DATA);
        EXPECT_EQ(session.CurrentChannel(), 0);
    }
}

TEST_F(SessionChannelMapTest, KeepsCurrentChannelWhileSendingChannelData) {
    ChannelMapTestSession session;
    constexpr uint32_t request_id = 42;

    session.ExecuteSetChannelEvt({ChannelRequest(1, true), request_id});

    auto events = session.TakeFlowControlEvents();
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(session.CurrentChannel(), 0);
    EXPECT_EQ(events.front().first.request_id, request_id);
    EXPECT_EQ(events.front().second.completed_channel(), 1);
    EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::COMPLETED);
}

TEST_F(SessionChannelMapTest, UsesRequestIdForRasterTileSync) {
    ChannelMapTestSession session;
    constexpr uint32_t request_id = 42;

    session.OnSetImageChannels(ChannelRequest(1, true), request_id);

    auto headers = session.TakeOutgoingEventHeaders();
    std::vector<EventHeader> sync_headers;
    std::copy_if(headers.begin(), headers.end(), std::back_inserter(sync_headers),
        [](const auto& header) { return header.GetType() == CARTA::EventType::RASTER_TILE_SYNC; });
    ASSERT_EQ(sync_headers.size(), 2);
    EXPECT_TRUE(std::all_of(
        sync_headers.begin(), sync_headers.end(), [request_id](const auto& header) { return header.request_id == request_id; }));
}

TEST_F(SessionChannelMapTest, RejectsInvalidChannelMapRequests) {
    ChannelMapTestSession session;

    session.ExecuteSetChannelEvt({ChannelRequest(session.Depth(), true), 42});

    auto events = session.TakeFlowControlEvents();
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::REJECTED);
    EXPECT_FALSE(events.front().second.message().empty());
}

TEST_F(SessionChannelMapTest, RejectsUnavailableComputedStokesBeforeSendingTiles) {
    ChannelMapTestSession session;
    auto result = session.OnSetImageChannels(ChannelRequest(1, true, CARTA::Plinear));
    EXPECT_EQ(result.status, CARTA::ChannelMapFlowControl::REJECTED);
    auto headers = session.TakeOutgoingEventHeaders();
    ASSERT_EQ(headers.size(), 1);
    EXPECT_EQ(headers.front().GetType(), CARTA::EventType::ERROR_DATA);
}

TEST_F(SessionChannelMapTest, RejectsRequestsForMissingFiles) {
    ChannelMapTestSession session;
    auto request = ChannelRequest(1, true);
    request.set_file_id(99);

    session.ExecuteSetChannelEvt({request, 42});

    auto events = session.TakeFlowControlEvents();
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::REJECTED);
}

TEST_F(SessionChannelMapTest, CompletesIncompleteTileGenerationWithSuccessfulCount) {
    ChannelMapTestSession session;
    auto request = ChannelRequest(1, true);
    request.mutable_required_tiles()->add_tiles(Tile::Encode(0, 0, 0));
    request.mutable_required_tiles()->set_tiles(0, Tile::Encode(0, 0, 1));

    auto result = session.OnSetImageChannels(request);

    EXPECT_EQ(result.status, CARTA::ChannelMapFlowControl::COMPLETED);
    auto sync_messages = session.TakeRasterTileSync();
    ASSERT_EQ(sync_messages.size(), 2);
    EXPECT_EQ(sync_messages.front().tile_count(), 2);
    EXPECT_EQ(sync_messages.back().tile_count(), 1);
    EXPECT_TRUE(sync_messages.back().end_sync());
}

TEST_F(SessionChannelMapTest, GeneratesTilesFromMultipleLayers) {
    ChannelMapTestSession session(FitsImages() / "500x500.fits");
    auto request = ChannelRequest(0, true);
    request.mutable_required_tiles()->add_tiles(Tile::Encode(0, 0, 1));

    auto result = session.OnSetImageChannels(request);

    EXPECT_EQ(result.status, CARTA::ChannelMapFlowControl::COMPLETED);
    auto raster_tiles = session.TakeRasterTileData();
    ASSERT_EQ(raster_tiles.size(), 2);
    EXPECT_TRUE(std::any_of(raster_tiles.begin(), raster_tiles.end(), [](const auto& data) { return data.tiles(0).layer() == 0; }));
    EXPECT_TRUE(std::any_of(raster_tiles.begin(), raster_tiles.end(), [](const auto& data) { return data.tiles(0).layer() == 1; }));
}

TEST_F(SessionChannelMapTest, UsesHdf5MipmapsForAdditionalChannels) {
    auto loader = std::make_shared<TrackingHdf5Loader>((Hdf5Images() / "1000x1000x2_nans.hdf5").string());
    ChannelMapTestSession session(loader);
    ASSERT_TRUE(loader->HasMip(4));

    auto result = session.OnSetImageChannels(ChannelRequest(1, true));

    EXPECT_EQ(result.status, CARTA::ChannelMapFlowControl::COMPLETED);
    EXPECT_EQ(loader->downsampled_raster_loads, 1);
    EXPECT_FALSE(session.IsChannelCached(1, 0));
}

TEST_F(SessionChannelMapTest, ReadsOnlyTheTileOfCurrentChannelAtFullResolution) {
    auto loader = std::make_shared<TrackingHdf5Loader>((Hdf5Images() / "1000x1000x2_nans.hdf5").string());
    ChannelMapTestSession session(loader);
    auto request = ChannelRequest(0, true);
    request.mutable_required_tiles()->set_tiles(0, Tile::Encode(0, 0, 2));

    auto result = session.OnSetImageChannels(request);

    EXPECT_EQ(result.status, CARTA::ChannelMapFlowControl::COMPLETED);
    EXPECT_EQ(loader->downsampled_raster_loads, 0);
    EXPECT_FALSE(session.IsChannelCached(0, 0));
}

TEST_F(SessionChannelMapTest, ChannelDataRequestsDoNotGenerateOverlays) {
    ChannelMapTestSession session;
    session.EnableContours();

    session.OnSetImageChannels(ChannelRequest(1, true));

    auto headers = session.TakeOutgoingEventHeaders();
    EXPECT_EQ(std::count_if(headers.begin(), headers.end(),
                  [](const auto& header) { return header.GetType() == CARTA::EventType::CONTOUR_IMAGE_DATA; }),
        0);
    EXPECT_EQ(std::count_if(headers.begin(), headers.end(),
                  [](const auto& header) { return header.GetType() == CARTA::EventType::VECTOR_OVERLAY_TILE_DATA; }),
        0);
}

TEST_F(SessionChannelMapTest, CancelsSupersededQueuedRequests) {
    ChannelMapTestSession session;

    session.AddToSetChannelQueue(ChannelRequest(1, true), 41);
    session.AddToSetChannelQueue(ChannelRequest(2, true), 42);

    auto events = session.TakeFlowControlEvents();
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().first.request_id, 41);
    EXPECT_EQ(events.front().second.completed_channel(), 1);
    EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::CANCELLED);
}

TEST_F(SessionChannelMapTest, UsesRequestedStokesWithoutChangingCurrentStokes) {
    ChannelMapTestSession session(FitsImages() / "noise_4d.fits");

    session.OnSetImageChannels(ChannelRequest(0, true, 1));

    auto raster_tiles = session.TakeRasterTileData();
    ASSERT_EQ(raster_tiles.size(), 1);
    EXPECT_EQ(raster_tiles.front().stokes(), 1);
    EXPECT_EQ(session.CurrentStokes(), 0);
}

TEST_F(SessionChannelMapTest, EmptyRequestUpdatesCurrentChannel) {
    ChannelMapTestSession session;

    session.OnSetImageChannels(ChannelRequest(1, false));

    EXPECT_EQ(session.CurrentChannel(), 1);
}

TEST_F(SessionChannelMapTest, ChannelMapRequestKeepsQueuedChannelChange) {
    // An ordinary channel change, and a channel map request without tiles, which also changes the current channel
    for (bool channel_map_enabled : {false, true}) {
        ChannelMapTestSession session;

        auto channel_change = ChannelRequest(5, false);
        channel_change.set_channel_map_enabled(channel_map_enabled);
        session.AddToSetChannelQueue(channel_change, 40);
        session.AddToSetChannelQueue(ChannelRequest(1, true), 41);
        session.AddToSetChannelQueue(ChannelRequest(2, true), 42);

        // Only the older tile request is replaced
        auto events = session.TakeFlowControlEvents();
        ASSERT_EQ(events.size(), 1);
        EXPECT_EQ(events.front().first.request_id, 41);
        EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::CANCELLED);

        session.RunSetImageChannelsTask();
        EXPECT_EQ(session.CurrentChannel(), 5);

        // The tile request completes after the channel change, and does not change the current channel
        events = session.TakeFlowControlEvents();
        ASSERT_EQ(events.size(), channel_map_enabled ? 2 : 1);
        EXPECT_EQ(events.front().first.request_id, channel_map_enabled ? 40 : 42);
        EXPECT_EQ(events.back().first.request_id, 42);
        EXPECT_EQ(events.back().second.completed_channel(), 2);
        EXPECT_EQ(events.back().second.status(), CARTA::ChannelMapFlowControl::COMPLETED);

        // The next request starts a new task
        EXPECT_FALSE(session.ImageChannelTaskTestAndSet(ChannelMapTestSession::FILE_ID));
    }
}

TEST_F(SessionChannelMapTest, ChannelChangeReplacesAllQueuedRequests) {
    ChannelMapTestSession session;

    auto channel_change = ChannelRequest(5, false);
    channel_change.set_channel_map_enabled(false);
    session.AddToSetChannelQueue(channel_change, 40);
    session.AddToSetChannelQueue(ChannelRequest(2, true), 41);
    channel_change.set_channel(6);
    session.AddToSetChannelQueue(channel_change, 42);

    auto events = session.TakeFlowControlEvents();
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().first.request_id, 41);
    EXPECT_EQ(events.front().second.status(), CARTA::ChannelMapFlowControl::CANCELLED);

    session.RunSetImageChannelsTask();
    EXPECT_EQ(session.CurrentChannel(), 6);
    EXPECT_TRUE(session.TakeRasterTileData().empty());
}
