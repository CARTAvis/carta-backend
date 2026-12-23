/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <chrono>
#include <limits>
#include <thread>

#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Session/Session.h"

using namespace carta;

class OutputFileIdSession : public Session {
public:
    static constexpr int SOURCE_ID = 3;

    OutputFileIdSession() : Session(nullptr, nullptr, 0, "", nullptr) {
        // 10 x 10 pixels, 5 channels, Stokes IQUV
        EXPECT_TRUE(Open(SOURCE_ID));
    }

    // Opening an image queues a task that uses the session
    ~OutputFileIdSession() {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (IsStatsTaskQueued() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    bool Open(int file_id) {
        auto loader = FileLoader::GetLoader(FitsImages() / "noise_iquv.fits");
        loader->OpenFile("0");
        CARTA::OpenFileAck ack;
        return OnOpenFile(file_id, "noise_iquv.fits", loader->GetImage(), &ack);
    }

    bool IsOpen(int file_id) {
        return _frames.count(file_id) > 0;
    }

    bool Reserve(int file_id) {
        google::protobuf::RepeatedField<int32_t> requested_ids;
        requested_ids.Add(file_id);
        std::vector<int> file_ids;
        std::string message;
        return ReserveFileIds(requested_ids, 1, file_ids, message);
    }

    void Release(int file_id) {
        ReleaseFileIds({file_id});
    }

    CARTA::MomentResponse RequestMoments(const std::vector<int>& file_ids,
        const std::vector<CARTA::Moment>& moments = {CARTA::Moment::MEAN_OF_THE_SPECTRUM, CARTA::Moment::MAX_OF_THE_SPECTRUM}) {
        CARTA::MomentRequest request;
        request.set_file_id(SOURCE_ID);
        request.set_region_id(-1);
        request.set_axis(CARTA::MomentAxis::SPECTRAL);
        request.set_mask(CARTA::MomentMask::None);
        request.mutable_spectral_range()->set_min(0);
        request.mutable_spectral_range()->set_max(4);
        for (auto moment : moments) {
            request.add_moments(moment);
        }
        *request.mutable_output_file_ids() = {file_ids.begin(), file_ids.end()};
        _out_msgs.clear();
        OnMomentRequest(request, 0);
        return LastResponse<CARTA::MomentResponse>();
    }

    CARTA::PvResponse RequestPv(const std::vector<int>& file_ids) {
        // Set the region without OnSetRegion, which sends region data in another thread
        int region_id(-1);
        RegionState region_state(SOURCE_ID, CARTA::RegionType::LINE, {Message::Point(1, 1), Message::Point(8, 8)}, 0.0);
        _region_handler = std::make_unique<carta::RegionHandler>();
        EXPECT_TRUE(_region_handler->SetRegion(region_id, region_state, _frames.at(SOURCE_ID)->CoordinateSystem()));

        CARTA::PvRequest request;
        request.set_file_id(SOURCE_ID);
        request.set_region_id(region_id);
        request.set_width(3);
        *request.mutable_output_file_ids() = {file_ids.begin(), file_ids.end()};
        _out_msgs.clear();
        OnPvRequest(request, 0);
        return LastResponse<CARTA::PvResponse>();
    }

private:
    bool IsStatsTaskQueued() {
        std::lock_guard<std::mutex> guard(_stats_queue_mutex);
        return _is_stats_task_queued || GetRefCount() > 0;
    }

    // The response follows the progress messages. Each message has a header of 8 bytes.
    template <typename T>
    T LastResponse() {
        std::pair<std::vector<char>, bool> message;
        while (_out_msgs.try_pop(message)) {
        }
        T response;
        EXPECT_GT(message.first.size(), 8);
        EXPECT_TRUE(response.ParseFromArray(message.first.data() + 8, message.first.size() - 8));
        return response;
    }
};

TEST(OutputFileIdTest, MomentsUseTheRequestedIds) {
    OutputFileIdSession session;
    auto response = session.RequestMoments({9, 7});
    ASSERT_TRUE(response.success()) << response.message();
    ASSERT_EQ(response.open_file_acks_size(), 2);
    EXPECT_EQ(response.open_file_acks(0).file_id(), 9);
    EXPECT_EQ(response.open_file_acks(1).file_id(), 7);
    EXPECT_TRUE(session.IsOpen(9) && session.IsOpen(7));
}

TEST(OutputFileIdTest, PvImageUsesTheRequestedId) {
    OutputFileIdSession session;
    auto response = session.RequestPv({9});
    ASSERT_TRUE(response.success()) << response.message();
    EXPECT_EQ(response.open_file_ack().file_id(), 9);
    EXPECT_TRUE(session.IsOpen(9));
}

TEST(OutputFileIdTest, BackendChoosesUnusedIds) {
    OutputFileIdSession session;
    // The last opened image does not have the highest id
    ASSERT_TRUE(session.Open(6));
    ASSERT_TRUE(session.Open(5));
    auto response = session.RequestMoments({});
    ASSERT_TRUE(response.success()) << response.message();
    ASSERT_EQ(response.open_file_acks_size(), 2);
    EXPECT_EQ(response.open_file_acks(0).file_id(), 7);
    EXPECT_EQ(response.open_file_acks(1).file_id(), 8);
}

TEST(OutputFileIdTest, RefusesIdsThatCannotBeUsed) {
    OutputFileIdSession session;
    for (const auto& file_ids : std::vector<std::vector<int>>{{9}, {9, 9}, {9, -1}, {9, OutputFileIdSession::SOURCE_ID}}) {
        auto response = session.RequestMoments(file_ids);
        EXPECT_FALSE(response.success());
        EXPECT_FALSE(response.message().empty());
        EXPECT_EQ(response.open_file_acks_size(), 0);
        EXPECT_FALSE(session.IsOpen(9));
    }
    EXPECT_FALSE(session.RequestPv({OutputFileIdSession::SOURCE_ID}).success());
    EXPECT_TRUE(session.IsOpen(OutputFileIdSession::SOURCE_ID));
}

// Another request reserves id 9 while it makes an image
TEST(OutputFileIdTest, ReservedIdIsNotUsedByOthers) {
    OutputFileIdSession session;
    ASSERT_TRUE(session.Reserve(9));
    EXPECT_FALSE(session.Open(9));
    EXPECT_FALSE(session.IsOpen(9));
    EXPECT_FALSE(session.RequestMoments({9, 7}).success());
    EXPECT_FALSE(session.IsOpen(7));

    auto response = session.RequestMoments({});
    ASSERT_EQ(response.open_file_acks_size(), 2);
    EXPECT_EQ(response.open_file_acks(0).file_id(), 10);
    EXPECT_EQ(response.open_file_acks(1).file_id(), 11);

    session.Release(9);
    EXPECT_TRUE(session.Open(9));
}

TEST(OutputFileIdTest, RequestReleasesItsIds) {
    OutputFileIdSession session;
    ASSERT_TRUE(session.RequestMoments({9, 7}).success());
    EXPECT_TRUE(session.Open(9)); // replaces the moment image
    session.OnCloseFile(Message::CloseFile(7));
    EXPECT_TRUE(session.RequestPv({7}).success());
}

// There is no median coordinate without a mask
TEST(OutputFileIdTest, LeftOutMomentKeepsTheIdsOfTheOthers) {
    OutputFileIdSession session;
    auto response = session.RequestMoments(
        {9, 8, 7}, {CARTA::Moment::MEAN_OF_THE_SPECTRUM, CARTA::Moment::MEDIAN_COORDINATE, CARTA::Moment::MAX_OF_THE_SPECTRUM});
    ASSERT_TRUE(response.success()) << response.message();
    ASSERT_EQ(response.open_file_acks_size(), 2);
    EXPECT_EQ(response.open_file_acks(0).file_id(), 9);
    EXPECT_EQ(response.open_file_acks(1).file_id(), 7);
    EXPECT_TRUE(session.Open(8));
}

TEST(OutputFileIdTest, FailsWithoutUnusedIds) {
    OutputFileIdSession session;
    ASSERT_TRUE(session.Open(std::numeric_limits<int>::max() - 1));
    auto response = session.RequestMoments({});
    EXPECT_FALSE(response.success());
    EXPECT_FALSE(response.message().empty());
    EXPECT_EQ(response.open_file_acks_size(), 0);
    EXPECT_TRUE(session.RequestPv({}).success());
}
