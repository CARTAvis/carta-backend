/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "DataStream/Compression.h"
#include "DataStream/Contouring.h"
#include "ImageData/FileLoader.h"
#include "Util/Message.h"
#include "src/Frame/Frame.h"

class ContourTest : public ::testing::Test {
public:
    static CARTA::SetContourParameters SetContourParameters(uint32_t file_id, uint32_t ref_file_id, int32_t x_min, int32_t x_max,
        int32_t y_min, int32_t y_max, const std::vector<double>& levels, CARTA::SmoothingMode smoothing_mode, int32_t smoothing_factor,
        int32_t decimation_factor, int32_t compression_level, int32_t contour_chunk_size) {
        CARTA::SetContourParameters message;
        message.set_file_id(file_id);
        message.set_reference_file_id(ref_file_id);
        auto* image_bounds = message.mutable_image_bounds();
        image_bounds->set_x_min(x_min);
        image_bounds->set_x_max(x_max);
        image_bounds->set_y_min(y_min);
        image_bounds->set_y_max(y_max);
        for (auto level : levels) {
            message.add_levels(level);
        }
        message.set_smoothing_mode(smoothing_mode);
        message.set_smoothing_factor(smoothing_factor);
        message.set_decimation_factor(decimation_factor);
        message.set_compression_level(compression_level);
        message.set_contour_chunk_size(contour_chunk_size);
        return message;
    }

    void GenerateContour(fs::path file_path, const CARTA::SmoothingMode& smoothing_mode) {
        auto loader = carta::FileLoader::GetLoader(file_path);
        std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));

        spdlog::info("The generated image contains random pixels values with mean = 0 and STD = 1.");
        std::vector<double> levels{0, -1, 1}; // Contour levels

        auto set_contour_params =
            ContourTest::SetContourParameters(0, 0, 0, frame->Width(), 0, frame->Height(), levels, smoothing_mode, 4, 4, 8, 100000);

        EXPECT_TRUE(frame->SetContourParameters(set_contour_params));

        std::unordered_map<double, double> progresses;
        std::unordered_map<double, std::vector<float>> vertices_map;
        // Initialize vertices map with requested contour levels
        for (auto level : levels) {
            vertices_map[level] = {};
        }

        auto callback = [&](double level, double progress, const std::vector<float>& vertices, const std::vector<int>& indices) {
            std::unique_lock<std::mutex> ulock(_callback_mutex);
            if (vertices_map.count(level)) {
                vertices_map[level].insert(vertices_map[level].end(), vertices.begin(), vertices.end());
            }
            progresses[level] = progress;
            ulock.unlock();
        };
        EXPECT_TRUE(frame->ContourImage(callback, frame->CurrentZ()));

        // Check the number of resulting contour levels
        EXPECT_EQ(progresses.size(), levels.size());

        // Check are contour progresses completely for all contour levels
        for (auto progress : progresses) {
            EXPECT_DOUBLE_EQ(progress.second, 1);
        }

        std::shared_ptr<DataReader> reader = nullptr;
        if (file_path.parent_path().filename() == "fits") {
            reader.reset(new FitsDataReader(file_path));
        } else {
            reader.reset(new Hdf5DataReader(file_path));
        }

        for (auto vertices_level : vertices_map) {
            // Fill in vertices coordinates
            std::vector<std::pair<double, double>> coords;
            for (int i = 0; i < vertices_level.second.size() / 2; ++i) {
                double x = vertices_level.second[i * 2];
                double y = vertices_level.second[i * 2 + 1];
                coords.emplace_back(std::make_pair(x, y));
            }

            // Check are they real vertices
            int count(0);
            for (auto coord : coords) {
                if (smoothing_mode == CARTA::SmoothingMode::NoSmoothing) {
                    // Only verify vertices coordinate which are calculated from raw pixels, i.e., with no smoothing mode
                    EXPECT_TRUE(IsVertex(reader, coord.first, coord.second, vertices_level.first, frame->Width(), frame->Height()));
                }
                ++count;
            }
            spdlog::info("For contour level {}, number of vertices is {}", vertices_level.first, count);
        }
    }

    bool IsVertex(const std::shared_ptr<DataReader>& reader, double x, double y, double level, int width, int height) {
        // Shift to pixel coordinate
        x -= 0.5;
        y -= 0.5;
        int pt_x = (int)floor(x);
        int pt_y = (int)floor(y);

        if (!InImage(pt_x, pt_y, width, height)) {
            return false;
        }

        double pt1_pix = (double)(reader->ReadPointXY(pt_x, pt_y));
        pt1_pix = std::isnan(pt1_pix) ? -std::numeric_limits<float>::max() : pt1_pix;

        auto is_vertex = [&](int x, int y) {
            if (InImage(x, y, width, height)) {
                double pt2_pix = (double)(reader->ReadPointXY(x, y));
                pt2_pix = std::isnan(pt2_pix) ? -std::numeric_limits<float>::max() : pt2_pix;
                if ((pt1_pix <= level && level <= pt2_pix) || (pt2_pix <= level && level <= pt1_pix)) {
                    return true;
                }
            }
            return false;
        };

        return (is_vertex(pt_x - 1, pt_y - 1) || is_vertex(pt_x, pt_y - 1) || is_vertex(pt_x - 1, pt_y) || is_vertex(pt_x + 1, pt_y + 1) ||
                is_vertex(pt_x, pt_y + 1) || is_vertex(pt_x + 1, pt_y) || is_vertex(pt_x - 1, pt_y + 1) || is_vertex(pt_x + 1, pt_y - 1));
    }

    bool InImage(int x, int y, int width, int height) {
        return (0 <= x && x < width && 0 <= y && y < height);
    }

private:
    std::mutex _callback_mutex;
};

TEST_F(ContourTest, NoSmoothingFitsFile) {
    GenerateContour(FitsImages() / "500x500.fits", CARTA::SmoothingMode::NoSmoothing);
}
TEST_F(ContourTest, NoSmoothingFitsFileNaN) {
    GenerateContour(FitsImages() / "500x500_nans.fits", CARTA::SmoothingMode::NoSmoothing);
}

TEST_F(ContourTest, GaussianBlurFitsFile) {
    GenerateContour(FitsImages() / "500x500.fits", CARTA::SmoothingMode::GaussianBlur);
}
TEST_F(ContourTest, GaussianBlurFitsFileNaN) {
    GenerateContour(FitsImages() / "500x500_nans.fits", CARTA::SmoothingMode::GaussianBlur);
}

TEST_F(ContourTest, BlockAverageFitsFile) {
    GenerateContour(FitsImages() / "500x500.fits", CARTA::SmoothingMode::BlockAverage);
}
TEST_F(ContourTest, BlockAverageFitsFileNaN) {
    GenerateContour(FitsImages() / "500x500_nans.fits", CARTA::SmoothingMode::BlockAverage);
}

TEST_F(ContourTest, NoSmoothingHdf5File) {
    GenerateContour(Hdf5Images() / "500x500.hdf5", CARTA::SmoothingMode::NoSmoothing);
}
TEST_F(ContourTest, NoSmoothingHdf5FileNaN) {
    GenerateContour(Hdf5Images() / "500x500_nans.hdf5", CARTA::SmoothingMode::NoSmoothing);
}

TEST_F(ContourTest, GaussianBlurHdf5File) {
    GenerateContour(Hdf5Images() / "500x500.hdf5", CARTA::SmoothingMode::GaussianBlur);
}
TEST_F(ContourTest, GaussianBlurHdf5FileNaN) {
    GenerateContour(Hdf5Images() / "500x500_nans.hdf5", CARTA::SmoothingMode::GaussianBlur);
}

TEST_F(ContourTest, BlockAverageHdf5File) {
    GenerateContour(Hdf5Images() / "500x500.hdf5", CARTA::SmoothingMode::BlockAverage);
}

TEST_F(ContourTest, BlockAverageHdf5FileNaN) {
    GenerateContour(Hdf5Images() / "500x500_nans.hdf5", CARTA::SmoothingMode::BlockAverage);
}

TEST_F(ContourTest, ImageTooSmallForGaussianBlurIsNotSmoothed) {
    std::shared_ptr<carta::FileLoader> loader(carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits"));
    Frame frame(0, loader, "0");
    auto get_vertices = [&](CARTA::SmoothingMode smoothing_mode, int smoothing_factor) {
        std::vector<float> all_vertices;
        frame.SetContourParameters(SetContourParameters(0, 0, 0, 10, 0, 10, {1}, smoothing_mode, smoothing_factor, 4, 8, 100000));
        auto callback = [&](double, double, const std::vector<float>& vertices, const std::vector<int>&) { all_vertices = vertices; };
        EXPECT_TRUE(frame.ContourImage(callback, frame.CurrentZ()));
        return all_vertices;
    };

    auto unsmoothed = get_vertices(CARTA::SmoothingMode::NoSmoothing, 1);
    EXPECT_FALSE(unsmoothed.empty());
    // The blur takes factor - 1 pixels off each side, which leaves 2 x 2 pixels, none, and less than none
    EXPECT_NE(get_vertices(CARTA::SmoothingMode::GaussianBlur, 5), unsmoothed);
    EXPECT_EQ(get_vertices(CARTA::SmoothingMode::GaussianBlur, 6), unsmoothed);
    EXPECT_EQ(get_vertices(CARTA::SmoothingMode::GaussianBlur, 17), unsmoothed);
}

TEST(ContourEncodingTest, RepeatedHalfTieVerticesRoundTheSameInTheTail) {
    const std::vector<float> vertices{0.5f, -0.5f, 1.0f, 1.0f, 0.5f, -0.5f};
    // The first vertex is in a SIMD block and its duplicate is in the tail.
    std::vector<int32_t> expected{2, -2, 5, 5, 2, -2};
    carta::EncodeIntegers(expected, true);

    std::vector<int32_t> encoded;
    carta::RoundAndEncodeVertices(vertices, encoded, 5.0f);
    EXPECT_EQ(encoded, expected);
}

TEST(ContourTracingTest, SingleRowHasNoContours) {
    // The rows before and after the image row are not part of the image
    std::vector<float> rows{0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0};
    std::vector<std::vector<float>> vertices;
    std::vector<std::vector<int32_t>> indices;
    carta::TraceContours(rows.data() + 4, 4, 1, 1, 0, {0.5}, vertices, indices, 100000,
        [](double, double, const std::vector<float>&, const std::vector<int32_t>&) {});
    ASSERT_EQ(vertices.size(), 1);
    EXPECT_TRUE(vertices[0].empty());
}

TEST(ContourTracingTest, ContourFromTopEdgeOfImageIsStraight) {
    // Every row falls from 4 to 1, so the contour at 2.25 is a vertical line, three quarters of the way from the second pixel to the third
    std::vector<float> image{4, 3, 2, 1, 4, 3, 2, 1, 4, 3, 2, 1};
    std::vector<std::vector<float>> vertices;
    std::vector<std::vector<int32_t>> indices;
    carta::TraceContours(image.data(), 4, 3, 1, 0, {2.25}, vertices, indices, 100000,
        [](double, double, const std::vector<float>&, const std::vector<int32_t>&) {});
    ASSERT_EQ(vertices.size(), 1);
    EXPECT_EQ(vertices[0], (std::vector<float>{2.25, 2.5, 2.25, 1.5, 2.25, 0.5}));

    // An infinite pixel at the edge must not give NaN
    image[8] = std::numeric_limits<float>::infinity();
    carta::TraceContours(image.data(), 4, 3, 1, 0, {4.5}, vertices, indices, 100000,
        [](double, double, const std::vector<float>&, const std::vector<int32_t>&) {});
    ASSERT_FALSE(vertices[0].empty());
    EXPECT_FLOAT_EQ(vertices[0][0], 1.5);
}
