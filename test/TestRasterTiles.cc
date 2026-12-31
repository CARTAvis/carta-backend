/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "ImageData/FileLoader.h"
#include "ReadHookImage.h"
#include "Session/Session.h"
#include "Util/Message.h"
#include "src/Frame/Frame.h"

using namespace carta;
using ::testing::ElementsAre;

static constexpr int FILE_ID = 0;

class TilesSession : public Session {
public:
    TilesSession() : Session(nullptr, nullptr, 0, "", nullptr) {}

    void SetFrame(std::shared_ptr<Frame> frame) {
        _frames[FILE_ID] = std::move(frame);
    }

    // Types of the messages sent so far, in order.
    std::vector<CARTA::EventType> SentEvents() {
        std::vector<CARTA::EventType> events;
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
            events.push_back(static_cast<CARTA::EventType>(Message::GetEventHeader({message.first.data(), message.first.size()}).type));
        }
        return events;
    }

    using Session::DeleteFrame;
};

class RasterTilesTest : public ::testing::Test {
public:
    static CARTA::AddRequiredTiles RequiredTiles() {
        return Message::AddRequiredTiles(FILE_ID, CARTA::CompressionType::NONE, 0, {Tile::Encode(0, 0, 0)});
    }

    static std::shared_ptr<ReadHookImage> Image() {
        return std::make_shared<ReadHookImage>(casacore::IPosition(3, 16, 16, 2));
    }

    // Runs a function on another thread, as the session does for messages, and waits for it.
    static void RunOnThread(std::function<void()> function) {
        std::thread(function).join();
    }
};

// Closes one file, or all files.
class RasterTilesCloseTest : public RasterTilesTest, public ::testing::WithParamInterface<int> {};

TEST_F(RasterTilesTest, SendsRequiredTiles) {
    TilesSession session;
    session.SetFrame(std::make_shared<Frame>(0, FileLoader::GetLoader(Image(), ""), ""));

    session.OnAddRequiredTiles(RequiredTiles());

    EXPECT_THAT(session.SentEvents(),
        ElementsAre(CARTA::EventType::RASTER_TILE_SYNC, CARTA::EventType::RASTER_TILE_DATA, CARTA::EventType::RASTER_TILE_SYNC));
}

TEST_P(RasterTilesCloseTest, RequestWhileFrameIsDestroyed) {
    TilesSession session;
    bool destroyed(false);
    session.SetFrame(std::shared_ptr<Frame>(new Frame(0, FileLoader::GetLoader(Image(), ""), ""), [&](Frame* frame) {
        RunOnThread([&]() { session.OnAddRequiredTiles(RequiredTiles()); });
        delete frame;
        destroyed = true;
    }));

    session.DeleteFrame(GetParam());

    EXPECT_TRUE(destroyed);
    EXPECT_TRUE(session.SentEvents().empty());
}

TEST_P(RasterTilesCloseTest, CloseWhileTileIsRead) {
    TilesSession session;
    auto image = Image();
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(image, ""), "");
    std::weak_ptr<Frame> weak_frame(frame);
    session.SetFrame(std::move(frame));

    std::atomic<bool> closed(false);
    image->SetReadHook([&](const casacore::Slicer&) {
        if (!closed.exchange(true)) {
            RunOnThread([&]() { session.DeleteFrame(GetParam()); });
            EXPECT_FALSE(weak_frame.expired()) << "The frame was destroyed while its tile is read";
        }
    });

    session.OnAddRequiredTiles(RequiredTiles(), 1); // not the current channel, so it is read from the image

    EXPECT_TRUE(closed);
    EXPECT_TRUE(weak_frame.expired());
    EXPECT_THAT(session.SentEvents(), ElementsAre(CARTA::EventType::RASTER_TILE_SYNC)); // the start, sent before the file closed
}

INSTANTIATE_TEST_SUITE_P(, RasterTilesCloseTest, ::testing::Values(FILE_ID, ALL_FILES),
    [](const ::testing::TestParamInfo<int>& info) { return info.param == ALL_FILES ? "AllFiles" : "OneFile"; });
