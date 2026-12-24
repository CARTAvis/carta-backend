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
