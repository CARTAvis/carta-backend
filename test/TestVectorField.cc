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
static const int IMAGE_STOKES = 4;
// Three tiles at full resolution
static const int WIDE_IMAGE_WIDTH = 2 * TILE_SIZE + IMAGE_WIDTH;
static const auto WAIT_LIMIT = std::chrono::seconds(10);

// An image whose pixel values are the channel number plus one, plus 10 times the Stokes index if it has a Stokes axis. It can hold the
// next slice read until the test releases it. Its clones, such as the ones that casacore::SubImage makes, share the data and the gate.
class BlockingImage : public casacore::TempImage<float> {
public:
    BlockingImage(int width = IMAGE_WIDTH, bool stokes_axis = false)
        : casacore::TempImage<float>(
              casacore::TiledShape(stokes_axis ? casacore::IPosition(4, width, IMAGE_HEIGHT, IMAGE_STOKES, IMAGE_DEPTH)
                                               : casacore::IPosition(3, width, IMAGE_HEIGHT, IMAGE_DEPTH)),
              stokes_axis ? casacore::CoordinateUtil::defaultCoords4D() : casacore::CoordinateUtil::defaultCoords3D()),
          _gate(std::make_shared<Gate>()) {
        for (int z = 0; z < IMAGE_DEPTH; ++z) {
            if (stokes_axis) {
                for (int stokes = 0; stokes < IMAGE_STOKES; ++stokes) {
                    casacore::Array<float> plane(casacore::IPosition(4, width, IMAGE_HEIGHT, 1, 1), z + 1.0f + 10 * stokes);
                    putSlice(plane, casacore::IPosition(4, 0, 0, stokes, z));
                }
            } else {
                casacore::Array<float> plane(casacore::IPosition(3, width, IMAGE_HEIGHT, 1), z + 1.0f);
                putSlice(plane, casacore::IPosition(3, 0, 0, z));
            }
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

// Gives the tests the steps of a vector field calculation
class VectorFieldFrame : public Frame {
public:
    using Frame::CurrentZStokes;
    using Frame::DoVectorFieldCalculation;
    using Frame::FillImageCache;
    using Frame::GetRasterData;
    using Frame::InvalidateImageCache;

    uint64_t Generation() {
        int z, stokes;
        uint64_t generation;
        CurrentZStokes(z, stokes, generation);
        return generation;
    }
    using Frame::Frame;
    VectorField& GetVectorField() {
        return _vector_field;
    }

    // Changes the current channel and the image cache, as SetImageChannels does, while waiting() runs with the cache locked
    void ChangeChannelWhile(int z, float cache_value, std::function<void()> waiting) {
        queuing_rw_mutex_scoped cache_lock(&_cache_mutex, true);
        waiting();
        {
            std::lock_guard<std::mutex> lock(_z_stokes_mutex);
            _z_index = z;
            ++_z_stokes_generation;
        }
        std::fill_n(_image_cache.get(), _image_cache_size, cache_value);
        _image_cache_z = z;
    }
};

class VectorFieldTest : public ::testing::Test {
public:
    struct TileResult {
        int channel;
        float value;
    };

    void SetUp() override {
        OpenImage(IMAGE_WIDTH, false);
    }

    void OpenImage(int width, bool stokes_axis) {
        _image = std::make_shared<BlockingImage>(width, stokes_axis);
        auto loader = carta::FileLoader::GetLoader(_image, "blocking_image");
        // Without the image cache, the vector field reads the image through the loader, as it does after a channel change invalidates the
        // cache
        bool load_image_cache(false);
        _frame = std::make_unique<VectorFieldFrame>(0, loader, "0", DEFAULT_Z, load_image_cache);
        ASSERT_TRUE(_frame->IsValid());
        ASSERT_TRUE(_frame->SetVectorOverlayParameters(VectorOverlayParameters(FLOAT_NAN)));
    }

    // The first pixel value of an intensity tile
    static bool FirstValue(const CARTA::TileData& tile, float& value) {
        if (tile.image_data().size() < sizeof(float)) {
            ADD_FAILURE() << "an intensity tile has no data";
            return false;
        }
        std::memcpy(&value, tile.image_data().data(), sizeof(float));
        return true;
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
                if (FirstValue(tile, value)) {
                    results.push_back({response.channel(), value});
                }
            }
        };
        EXPECT_TRUE(_frame->CalculateVectorField(callback));
        return results;
    }

    // Runs a vector field calculation that holds its first tile while change() runs, and returns the number of tiles it sent
    int TilesSentWhenChangedAfterFirstTile(std::function<void()> change) {
        std::mutex mutex;
        std::condition_variable condition;
        bool first_tile_held(false), release(false);
        int tiles_sent(0);

        std::thread calculation([&] {
            _frame->CalculateVectorField([&](CARTA::VectorOverlayTileData& response) {
                std::unique_lock<std::mutex> lock(mutex);
                if (tiles_sent++ == 0) {
                    first_tile_held = true;
                    condition.notify_all();
                    EXPECT_TRUE(condition.wait_for(lock, WAIT_LIMIT, [&] { return release; })) << "the first tile was not released";
                }
            });
        });

        bool held(false);
        {
            std::unique_lock<std::mutex> lock(mutex);
            held = condition.wait_for(lock, WAIT_LIMIT, [&] { return first_tile_held; });
        }
        if (held) {
            change();
        } else {
            ADD_FAILURE() << "the calculation sent no tile";
        }
        {
            std::unique_lock<std::mutex> lock(mutex);
            release = true;
            condition.notify_all();
        }
        calculation.join();
        return tiles_sent;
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
    std::unique_ptr<VectorFieldFrame> _frame;
};

TEST_F(VectorFieldTest, TileValuesMatchTheirChannel) {
    auto results = CalculateVectorField();
    ASSERT_FALSE(results.empty());
    for (auto result : results) {
        EXPECT_EQ(result.channel, 0);
        EXPECT_FLOAT_EQ(result.value, 1);
    }

    std::string message;
    ASSERT_TRUE(_frame->SetImageChannels(2, 0, message));
    results = CalculateVectorField();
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
    // The channel and Stokes change together with the generation, so wait for the generation
    uint64_t generation = _frame->Generation();
    auto is_changed = [&] { return _frame->Generation() != generation; };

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

TEST_F(VectorFieldTest, ClearAfterSettingsAreRead) {
    // A calculation reads the settings when it finds that the vector field is not cleared
    int z, stokes;
    uint64_t generation;
    _frame->CurrentZStokes(z, stokes, generation);
    std::vector<TileResult> results;
    auto callback = [&](CARTA::VectorOverlayTileData& response) { results.push_back({response.channel(), 0}); };
    VectorField::Settings settings;
    ASSERT_FALSE(_frame->GetVectorField().ClearParameters(callback, z, settings));

    // Then the frontend clears the vector overlay with no smoothing factor, which the backend stores as 0
    CARTA::SetVectorOverlayParameters clear = VectorOverlayParameters(FLOAT_NAN);
    clear.set_smoothing_factor(0);
    clear.set_stokes_intensity(-1);
    clear.set_stokes_angle(-1);
    ASSERT_TRUE(_frame->SetVectorOverlayParameters(clear));

    // The calculation has the old settings, so it should send nothing, and it must not use the cleared settings
    EXPECT_TRUE(_frame->DoVectorFieldCalculation(callback, z, stokes, generation, settings));
    EXPECT_TRUE(results.empty());
}

TEST_F(VectorFieldTest, StopsAfterChannelChangesAndChangesBack) {
    OpenImage(WIDE_IMAGE_WIDTH, false);
    // The channel changes and changes back while the calculation sends its first tile. The change back starts its own calculation, so
    // this one should send no more tiles.
    int tiles_sent = TilesSentWhenChangedAfterFirstTile([&] {
        std::string message;
        EXPECT_TRUE(_frame->SetImageChannels(1, 0, message));
        EXPECT_TRUE(_frame->SetImageChannels(0, 0, message));
    });
    EXPECT_EQ(tiles_sent, 1);
}

TEST_F(VectorFieldTest, StopsAfterStokesChanges) {
    OpenImage(WIDE_IMAGE_WIDTH, true);
    ASSERT_EQ(_frame->StokesAxis(), 2);
    int tiles_sent = TilesSentWhenChangedAfterFirstTile([&] {
        std::string message;
        EXPECT_TRUE(_frame->SetImageChannels(0, 1, message));
    });
    EXPECT_EQ(tiles_sent, 1);
}

TEST_F(VectorFieldTest, StokesValuesMatchCurrentStokes) {
    OpenImage(IMAGE_WIDTH, true);
    std::string message;
    ASSERT_TRUE(_frame->SetImageChannels(2, 1, message));
    auto results = CalculateVectorField();
    ASSERT_FALSE(results.empty());
    for (auto result : results) {
        EXPECT_EQ(result.channel, 2);
        EXPECT_FLOAT_EQ(result.value, 13);
    }
}

TEST_F(VectorFieldTest, OldTileIsNotSentAfterNewSettings) {
    struct Sent {
        int calculation;
        float value;
    };
    std::mutex mutex;
    std::condition_variable condition;
    std::vector<Sent> sent;
    bool old_tile_paused(false), release_old_tile(false), new_calculation_started(false), new_settings_applied(false),
        new_calculation_done(false);

    auto send = [&](int calculation, CARTA::VectorOverlayTileData& response) {
        for (const auto& tile : response.intensity_tiles()) {
            float value;
            if (FirstValue(tile, value)) {
                sent.push_back({calculation, value});
            }
        }
    };
    auto release = [&] {
        std::unique_lock<std::mutex> lock(mutex);
        release_old_tile = true;
        condition.notify_all();
    };

    // The old calculation pauses just before it sends its first tile
    std::thread old_calculation([&] {
        _frame->CalculateVectorField([&](CARTA::VectorOverlayTileData& response) {
            std::unique_lock<std::mutex> lock(mutex);
            old_tile_paused = true;
            condition.notify_all();
            EXPECT_TRUE(condition.wait_for(lock, WAIT_LIMIT, [&] { return release_old_tile; })) << "the old tile was not released";
            send(1, response);
        });
    });
    bool paused(false);
    {
        std::unique_lock<std::mutex> lock(mutex);
        paused = condition.wait_for(lock, WAIT_LIMIT, [&] { return old_tile_paused; });
    }
    if (!paused) {
        release();
        old_calculation.join();
        FAIL() << "the old calculation sent no tile";
    }

    // Change the threshold on the same channel and calculate again, while the old tile waits to be sent
    std::thread new_calculation([&] {
        {
            std::unique_lock<std::mutex> lock(mutex);
            new_calculation_started = true;
            condition.notify_all();
        }
        _frame->SetVectorOverlayParameters(VectorOverlayParameters(2));
        {
            std::unique_lock<std::mutex> lock(mutex);
            new_settings_applied = true;
        }
        _frame->CalculateVectorField([&](CARTA::VectorOverlayTileData& response) {
            std::unique_lock<std::mutex> lock(mutex);
            send(2, response);
        });
        std::unique_lock<std::mutex> lock(mutex);
        new_calculation_done = true;
        condition.notify_all();
    });

    {
        // The new calculation may wait for the old tile to be sent, so let the old tile go after a while. Without that wait, the new
        // calculation finishes first.
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, WAIT_LIMIT, [&] { return new_calculation_started; }));
        condition.wait_for(lock, std::chrono::seconds(1), [&] { return new_calculation_done; });
        // The settings cannot change while a tile of the old settings is being sent
        EXPECT_FALSE(new_settings_applied) << "the settings changed while a tile of the old settings was being sent";
    }
    release();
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

TEST_F(VectorFieldTest, SameSettingsWithoutThreshold) {
    // The frontend sends NaN for no threshold. The same settings again must not count as a change, which would stop a calculation.
    EXPECT_FALSE(_frame->SetVectorOverlayParameters(VectorOverlayParameters(FLOAT_NAN)));
    EXPECT_TRUE(_frame->SetVectorOverlayParameters(VectorOverlayParameters(2)));
    EXPECT_FALSE(_frame->SetVectorOverlayParameters(VectorOverlayParameters(2)));
}

TEST_F(VectorFieldTest, RasterDataOfAnotherChannelLeavesCacheUnlocked) {
    // Raster data of a channel that is not the current one is read from the image. While that read waits, a writer of the image cache,
    // such as a channel change, must not wait: a reader that holds the cache lock and asks for it again waits behind the writer.
    CARTA::ImageBounds bounds;
    bounds.set_x_min(0);
    bounds.set_x_max(IMAGE_WIDTH);
    bounds.set_y_min(0);
    bounds.set_y_max(IMAGE_HEIGHT);
    std::vector<float> data;
    _image->BlockNextSlice();
    std::thread reader([&] { EXPECT_TRUE(_frame->GetRasterData(2, data, bounds, 1)); });
    bool blocked = _image->WaitUntilBlocked();
    EXPECT_TRUE(blocked) << "the raster data was not read from the image";

    std::mutex mutex;
    std::condition_variable condition;
    bool invalidated(false);
    std::thread writer([&] {
        _frame->InvalidateImageCache();
        std::unique_lock<std::mutex> lock(mutex);
        invalidated = true;
        condition.notify_all();
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, std::chrono::seconds(2), [&] { return invalidated; }))
            << "the cache lock is held while the raster data is read from the image";
    }
    _image->Release();
    writer.join();
    reader.join();
    ASSERT_EQ(data.size(), IMAGE_WIDTH * IMAGE_HEIGHT);
    EXPECT_FLOAT_EQ(data[0], 3);
}

TEST_F(VectorFieldTest, RasterDataWhenChannelChangesBeforeCacheLock) {
    // The raster data of channel 0 waits for the cache lock while the cache changes to channel 2
    ASSERT_TRUE(_frame->FillImageCache());
    CARTA::ImageBounds bounds;
    bounds.set_x_min(0);
    bounds.set_x_max(IMAGE_WIDTH);
    bounds.set_y_min(0);
    bounds.set_y_max(IMAGE_HEIGHT);
    std::vector<float> data;
    std::thread reader;
    _frame->ChangeChannelWhile(2, 3.0f, [&] {
        reader = std::thread([&] { EXPECT_TRUE(_frame->GetRasterData(0, data, bounds, 1)); });
        // Nothing shows that the reader waits for the lock, so give it time to get there
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    });
    reader.join();
    ASSERT_EQ(data.size(), IMAGE_WIDTH * IMAGE_HEIGHT);
    EXPECT_FLOAT_EQ(data[0], 1);
}
