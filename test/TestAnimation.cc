/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Session/Session.h"
#include "src/Frame/Frame.h"

using namespace carta;

class AnimationSession : public Session {
public:
    AnimationSession() : Session(nullptr, nullptr, 0, "", nullptr) {
        _frames[0] = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    }
    void PlayFrame() {
        ExecuteAnimationFrameInner(*_animation_object, 1);
    }
};

// While an animation runs, the session sends no tiles for zoom and pan.
TEST(AnimationTest, TestClosingAnimatedImageStopsAnimation) {
    AnimationSession session;
    CARTA::StartAnimation start;
    start.set_frame_rate(5);
    ASSERT_TRUE(session.BuildAnimationObject(start, 0));
    ASSERT_TRUE(session.AnimationRunning());

    CARTA::CloseFile close;
    session.OnCloseFile(close);
    EXPECT_FALSE(session.AnimationRunning());
}

TEST(AnimationTest, TestTileConfirmedBeforeAnimationStarts) {
    // The frontend confirms tiles as soon as Play is pressed, but a worker thread starts the animation later.
    AnimationSession session;
    CARTA::AnimationFlowControl confirmation;
    session.HandleAnimationFlowControlEvt(confirmation);
    EXPECT_FALSE(session.AnimationRunning());
}

TEST(AnimationTest, TestNewAnimationEndsOldOne) {
    // Play, Stop and Play in quick succession start two animations, and the stop reaches neither. Only the last one may go on.
    AnimationSession session;
    CARTA::StartAnimation start;
    start.set_frame_rate(5);
    start.set_looping(true);
    auto old_animation = session.BuildAnimationObject(start, 0);
    auto new_animation = session.BuildAnimationObject(start, 0);
    EXPECT_FALSE(session.ExecuteAnimationFrame(old_animation));
    EXPECT_TRUE(session.ExecuteAnimationFrame(new_animation));
}

TEST(AnimationTest, TestMatchedAnimationPlaysItsPolarization) {
    class MatchedSession : public AnimationSession {
    public:
        MatchedSession() {
            _connected = false; // so that the frame queues no statistics task, which could outlive this session
            _frames[0] = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_iquv.fits"), "0");
            _frames[1] = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_4d.fits"), "0");
        }
        std::vector<int> ChannelsAndStokes() {
            return {_frames[0]->CurrentZ(), _frames[0]->CurrentStokes(), _frames[1]->CurrentZ(), _frames[1]->CurrentStokes()};
        }
    } session;

    CARTA::StartAnimation start;
    start.set_frame_rate(5);
    start.mutable_start_frame()->set_channel(3);
    start.mutable_start_frame()->set_stokes(2);
    auto& matched_channels = *(*start.mutable_matched_frames())[1].mutable_frame_numbers();
    for (float channel : {0, 1, 2, 4}) {
        matched_channels.Add(channel);
    }
    ASSERT_TRUE(session.BuildAnimationObject(start, 0));
    session.PlayFrame();
    EXPECT_EQ(session.ChannelsAndStokes(), (std::vector<int>{3, 2, 4, 0}));
}

TEST(AnimationTest, TestPolarizationOutsideListStopsAnimation) {
    for (int stokes : {-1, 4}) {
        SCOPED_TRACE(stokes);
        AnimationSession session;
        CARTA::StartAnimation start;
        start.set_frame_rate(5);
        start.mutable_start_frame()->set_stokes(stokes);
        ASSERT_TRUE(session.BuildAnimationObject(start, 0));
        session.PlayFrame();
        EXPECT_FALSE(session.AnimationRunning());
    }
}
