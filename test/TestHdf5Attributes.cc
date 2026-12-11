/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <unordered_set>

#include <gtest/gtest.h>

#include "ImageData/Hdf5Attributes.h"
#include "src/Frame/Frame.h"

#include "CommonTestUtilities.h"

using namespace carta;

class Hdf5AttributesTest : public ::testing::Test {};

TEST_F(Hdf5AttributesTest, TestAttributes) {
    auto padded = [](std::string s) { return fmt::format("{:<80}", s); };

    auto path = Hdf5Images() / "10x10_header.hdf5";
    Hdf5DataReader reader(path);

    casacore::Vector<casacore::String> attributes;
    Hdf5Attributes::ReadAttributes(reader.GroupId(), attributes);

    EXPECT_EQ(attributes.size(), 11);
    EXPECT_EQ((std::string)attributes[0], padded("SCHEMA_VERSION= '0.3'"));
    EXPECT_EQ((std::string)attributes[1], padded("HDF5_CONVERTER= 'fits2idia'"));
    // We don't test the version because we don't build the converter ourselves
    EXPECT_EQ((std::string)attributes[3], padded("SIMPLE  = T"));
    EXPECT_EQ((std::string)attributes[4], padded("BITPIX  = -32"));
    EXPECT_EQ((std::string)attributes[5], padded("NAXIS   = 2"));
    EXPECT_EQ((std::string)attributes[6], padded("NAXIS1  = 10"));
    EXPECT_EQ((std::string)attributes[7], padded("NAXIS2  = 10"));
    EXPECT_EQ((std::string)attributes[8], padded("EXTEND  = T"));
    EXPECT_EQ((std::string)attributes[9], padded("BSCALE  = 1.000000000000"));
    EXPECT_EQ((std::string)attributes[10], "END");
}

TEST_F(Hdf5AttributesTest, AttributesWithoutCreationOrder) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto copy_path = CopyHdf5ImageToV18Format(source_path, "noise_10px_10px_v18.hdf5");

    casacore::Vector<casacore::String> source_headers, copy_headers;
    Hdf5DataReader source_reader(source_path);
    Hdf5Attributes::ReadAttributes(source_reader.GroupId(), source_headers);
    Hdf5DataReader copy_reader(copy_path);
    ASSERT_GT(CountAttributesWithoutCreationOrder(copy_reader.GroupId()), 0);
    Hdf5Attributes::ReadAttributes(copy_reader.GroupId(), copy_headers);

    // The same cards, without empty ones, with SIMPLE first and END last
    ASSERT_EQ(copy_headers.size(), source_headers.size());
    EXPECT_EQ((std::string)copy_headers[0], fmt::format("{:<80}", "SIMPLE  = T"));
    EXPECT_EQ((std::string)copy_headers[copy_headers.size() - 1], "END");
    std::vector<std::string> source_cards(source_headers.begin(), source_headers.end());
    std::vector<std::string> copy_cards(copy_headers.begin(), copy_headers.end());
    for (const auto& card : copy_cards) {
        EXPECT_FALSE(card.empty());
    }
    std::sort(source_cards.begin(), source_cards.end());
    std::sort(copy_cards.begin(), copy_cards.end());
    EXPECT_EQ(copy_cards, source_cards);
}
