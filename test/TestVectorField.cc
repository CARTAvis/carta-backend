/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <thread>

#include <gtest/gtest.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>
#include <casacore/lattices/Lattices/LatticeIterInterface.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "src/Frame/Frame.h"

static const int IMAGE_WIDTH = 16;
static const int IMAGE_HEIGHT = 16;
static const int IMAGE_DEPTH = 3;
static const auto WAIT_LIMIT = std::chrono::seconds(10);

// An image whose pixel values are the channel number plus one. It can hold the next slice read until the test releases it. Its clones,
// such as the ones that casacore::SubImage makes, share the data and the gate.
class BlockingImage : public casacore::TempImage<float> {
public:
    BlockingImage()
        : casacore::TempImage<float>(casacore::TiledShape(casacore::IPosition(3, IMAGE_WIDTH, IMAGE_HEIGHT, IMAGE_DEPTH)),
              casacore::CoordinateUtil::defaultCoords3D()),
          _gate(std::make_shared<Gate>()) {
        for (int z = 0; z < IMAGE_DEPTH; ++z) {
            casacore::Array<float> plane(casacore::IPosition(3, IMAGE_WIDTH, IMAGE_HEIGHT, 1), z + 1.0f);
            putSlice(plane, casacore::IPosition(3, 0, 0, z));
        }
    }

    BlockingImage(const BlockingImage& other) : casacore::TempImage<float>(other), _gate(other._gate) {}

    casacore::ImageInterface<float>* cloneII() const override {
        return new BlockingImage(*this);
    }

    // casacore reads the image through an iterator or a slice
    casacore::LatticeIterInterface<float>* makeIter(const casacore::LatticeNavigator& navigator, casacore::Bool use_ref) const override {
        Pass();
        return casacore::TempImage<float>::makeIter(navigator, use_ref);
    }

    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override {
        Pass();
        return casacore::TempImage<float>::doGetSlice(buffer, section);
    }

    void BlockNextSlice() {
        std::unique_lock<std::mutex> lock(_gate->mutex);
        _gate->block_next = true;
    }

    bool WaitUntilBlocked() {
        std::unique_lock<std::mutex> lock(_gate->mutex);
        return _gate->condition.wait_for(lock, WAIT_LIMIT, [&] { return _gate->blocked; });
    }

    void Release() {
        std::unique_lock<std::mutex> lock(_gate->mutex);
        _gate->block_next = false;
        _gate->blocked = false;
        _gate->condition.notify_all();
    }

private:
    void Pass() const {
        std::unique_lock<std::mutex> lock(_gate->mutex);
        if (_gate->block_next) {
            _gate->block_next = false;
            _gate->blocked = true;
            _gate->condition.notify_all();
            _gate->condition.wait(lock, [&] { return !_gate->blocked; });
        }
    }

    struct Gate {
        std::mutex mutex;
        std::condition_variable condition;
        bool block_next = false;
        bool blocked = false;
    };
    std::shared_ptr<Gate> _gate;
};

class VectorFieldTest : public ::testing::Test {
public:
    struct TileResult {
        int channel;
        float value;
    };

    void SetUp() override {
        _image = std::make_shared<BlockingImage>();
        auto loader = carta::FileLoader::GetLoader(_image, "blocking_image");
        // Without the image cache, the vector field reads the image through the loader, as it does after a channel change invalidates the
        // cache
        bool load_image_cache(false);
        _frame = std::make_unique<Frame>(0, loader, "0", DEFAULT_Z, load_image_cache);
        ASSERT_TRUE(_frame->IsValid());
        ASSERT_TRUE(_frame->SetVectorOverlayParameters(VectorOverlayParameters(FLOAT_NAN)));
    }

    static CARTA::SetVectorOverlayParameters VectorOverlayParameters(float threshold) {
        CARTA::SetVectorOverlayParameters message;
        message.set_file_id(0);
        message.set_smoothing_factor(1);
        message.set_fractional(false);
        message.set_threshold(threshold);
        message.set_debiasing(false);
        message.set_stokes_intensity(0);
        message.set_stokes_angle(0);
        message.set_compression_type(CARTA::CompressionType::NONE);
        message.set_compression_quality(0);
        return message;
    }

    // Calculates the vector field and returns the channel label and the first pixel value of each tile sent
    std::vector<TileResult> CalculateVectorField() {
        std::vector<TileResult> results;
        auto callback = [&](CARTA::VectorOverlayTileData& response) {
            for (const auto& tile : response.intensity_tiles()) {
                float value;
                std::memcpy(&value, tile.image_data().data(), sizeof(float));
                results.push_back({response.channel(), value});
            }
        };
        EXPECT_TRUE(_frame->CalculateVectorField(callback));
        return results;
    }

    // Runs a vector field calculation that holds its first image read while change() runs, then releases the read once is_changed()
    std::vector<TileResult> CalculateVectorFieldDuring(std::function<void()> change, std::function<bool()> is_changed) {
        _image->BlockNextSlice();
        std::vector<TileResult> results;
        std::thread calculation([&] { results = CalculateVectorField(); });

        if (_image->WaitUntilBlocked()) {
            // The change can wait for the image read that the calculation holds
            std::thread changer(change);
            auto deadline = std::chrono::steady_clock::now() + WAIT_LIMIT;
            while (!is_changed() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            EXPECT_TRUE(is_changed());
            _image->Release();
            changer.join();
        } else {
            ADD_FAILURE() << "the calculation did not read the image";
            _image->Release();
        }

        calculation.join();
        return results;
    }

protected:
    std::shared_ptr<BlockingImage> _image;
    std::unique_ptr<Frame> _frame;
};

TEST_F(VectorFieldTest, TileValuesMatchTheirChannel) {
    for (auto result : CalculateVectorField()) {
        EXPECT_EQ(result.channel, 0);
        EXPECT_FLOAT_EQ(result.value, 1);
    }

    std::string message;
    ASSERT_TRUE(_frame->SetImageChannels(2, 0, message));
    auto results = CalculateVectorField();
    ASSERT_FALSE(results.empty());
    for (auto result : results) {
        EXPECT_EQ(result.channel, 2);
        EXPECT_FLOAT_EQ(result.value, 3);
    }
}

TEST_F(VectorFieldTest, ChannelChangeDuringCalculation) {
    auto change = [&] {
        std::string message;
        _frame->SetImageChannels(2, 0, message);
    };
    auto is_changed = [&] { return _frame->CurrentZ() == 2; };

    // The calculation started for channel 0, so none of its tiles may be labelled with another channel, and it should send nothing
    // because the frame moved to channel 2 while it ran
    auto results = CalculateVectorFieldDuring(change, is_changed);
    for (auto result : results) {
        EXPECT_FLOAT_EQ(result.value, result.channel + 1)
            << "a tile with data of channel " << result.value - 1 << " is labelled channel " << result.channel;
    }
    EXPECT_TRUE(results.empty());
}

TEST_F(VectorFieldTest, SettingsChangeDuringCalculation) {
    std::atomic<bool> changed(false);
    auto change = [&] {
        _frame->SetVectorOverlayParameters(VectorOverlayParameters(2));
        changed = true;
    };
    auto is_changed = [&] { return changed.load(); };

    // The new settings start their own calculation, so the one that started with the old settings should send nothing
    auto results = CalculateVectorFieldDuring(change, is_changed);
    EXPECT_TRUE(results.empty());
}

TEST_F(VectorFieldTest, ClearWhileCalculationStarts) {
    // Hold the calculation where it waits for the frame's task lock, after it found that the vector field is not cleared
    std::unique_lock<std::shared_mutex> task_lock(_frame->GetActiveTaskMutex());
    std::vector<TileResult> results;
    std::thread calculation([&] { results = CalculateVectorField(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // The frontend clears the vector overlay with no smoothing factor, which the backend stores as 0
    CARTA::SetVectorOverlayParameters clear = VectorOverlayParameters(FLOAT_NAN);
    clear.set_smoothing_factor(0);
    clear.set_stokes_intensity(-1);
    clear.set_stokes_angle(-1);
    _frame->SetVectorOverlayParameters(clear);
    task_lock.unlock();
    calculation.join();

    // The calculation started with the old settings, so it should send nothing, and it must not use the cleared settings
    EXPECT_TRUE(results.empty());
}

TEST_F(VectorFieldTest, OldTileIsNotSentAfterNewSettings) {
    struct Sent {
        int calculation;
        float value;
    };
    std::mutex mutex;
    std::condition_variable condition;
    std::vector<Sent> sent;
    bool old_tile_paused(false), release_old_tile(false), new_calculation_done(false);

    auto send = [&](int calculation, CARTA::VectorOverlayTileData& response) {
        for (const auto& tile : response.intensity_tiles()) {
            float value;
            std::memcpy(&value, tile.image_data().data(), sizeof(float));
            sent.push_back({calculation, value});
        }
    };

    // The old calculation pauses just before it sends its first tile
    std::thread old_calculation([&] {
        _frame->CalculateVectorField([&](CARTA::VectorOverlayTileData& response) {
            std::unique_lock<std::mutex> lock(mutex);
            old_tile_paused = true;
            condition.notify_all();
            condition.wait_for(lock, WAIT_LIMIT, [&] { return release_old_tile; });
            send(1, response);
        });
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(condition.wait_for(lock, WAIT_LIMIT, [&] { return old_tile_paused; })) << "the old calculation sent no tile";
    }

    // Change the threshold on the same channel and calculate again, while the old tile waits to be sent
    std::thread new_calculation([&] {
        _frame->SetVectorOverlayParameters(VectorOverlayParameters(2));
        _frame->CalculateVectorField([&](CARTA::VectorOverlayTileData& response) {
            std::unique_lock<std::mutex> lock(mutex);
            send(2, response);
        });
        std::unique_lock<std::mutex> lock(mutex);
        new_calculation_done = true;
        condition.notify_all();
    });

    {
        // The new calculation may wait for the old tile to be sent, so let the old tile go after a while
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait_for(lock, std::chrono::seconds(1), [&] { return new_calculation_done; });
        release_old_tile = true;
        condition.notify_all();
    }
    old_calculation.join();
    new_calculation.join();

    // Tiles of the new settings replace those of the old ones, so no tile of the old settings may follow one of the new settings
    bool new_tile_sent(false);
    for (const auto& tile : sent) {
        if (tile.calculation == 2) {
            new_tile_sent = true;
        } else {
            EXPECT_FALSE(new_tile_sent) << "a tile of the old settings was sent after a tile of the new settings";
        }
    }
    EXPECT_TRUE(new_tile_sent);
}
