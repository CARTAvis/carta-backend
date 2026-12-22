/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <algorithm>
#include <cctype>
#include <unordered_set>

#include <gtest/gtest.h>

#include "ImageData/FileLoader.h"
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

    // The cards which FITS requires in their FITS order, then the axis types, then the others by name
    std::vector<std::string> names;
    for (size_t i = 0; i + 1 < copy_cards.size(); ++i) {
        auto name = copy_cards[i].substr(0, copy_cards[i].find('='));
        names.push_back(name.substr(0, name.find_last_not_of(' ') + 1));
    }
    auto count_axes = [&](const std::string& prefix) {
        return std::count_if(names.begin(), names.end(), [&](const std::string& name) {
            return name.size() > prefix.size() && name.rfind(prefix, 0) == 0 &&
                   std::isdigit(static_cast<unsigned char>(name[prefix.size()]));
        });
    };
    std::vector<std::string> expected_names = {"SIMPLE", "BITPIX", "NAXIS"};
    for (int axis = 1; axis <= count_axes("NAXIS"); ++axis) {
        expected_names.push_back(fmt::format("NAXIS{}", axis));
    }
    int num_ctypes = count_axes("CTYPE");
    ASSERT_GT(num_ctypes, 0);
    for (int axis = 1; axis <= num_ctypes; ++axis) {
        expected_names.push_back(fmt::format("CTYPE{}", axis));
    }
    ASSERT_GT(names.size(), expected_names.size());
    EXPECT_EQ(std::vector<std::string>(names.begin(), names.begin() + expected_names.size()), expected_names);
    EXPECT_TRUE(std::is_sorted(names.begin() + expected_names.size(), names.end()));

    std::sort(source_cards.begin(), source_cards.end());
    std::sort(copy_cards.begin(), copy_cards.end());
    EXPECT_EQ(copy_cards, source_cards);
}

TEST_F(Hdf5AttributesTest, StringAndEmptyAttributes) {
    auto padded = [](std::string s) { return fmt::format("{:<80}", s); };
    auto path = CopyHdf5ImageToV18Format(Hdf5Images() / "noise_10px_10px.hdf5", "noise_10px_10px_v18_strings.hdf5");

    // Strings of variable size, as h5py writes them, and a fixed-size UTF-8 string
    const char* variable_ascii = "variable ascii";
    const char* variable_utf8 = "variable utf-8";
    std::string fixed_utf8 = "fixed utf-8";
    hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, H5T_VARIABLE);
    AddHdf5Attribute(path, "VARASCII", type, &variable_ascii);
    H5Tset_cset(type, H5T_CSET_UTF8);
    AddHdf5Attribute(path, "VARUTF8", type, &variable_utf8);
    // Characters of more than one byte, which FITS does not allow: the cards stay 80 bytes long, and the image opens
    const char* object = "caf\xc3\xa9";
    AddHdf5Attribute(path, "OBJECT", type, &object);
    const char* unit = "\xc2\xb5Jy/beam";
    {
        hid_t file = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
        hid_t group = H5Gopen2(file, "0", H5P_DEFAULT);
        EXPECT_GE(H5Adelete(group, "BUNIT"), 0);
        H5Gclose(group);
        H5Fclose(file);
    }
    AddHdf5Attribute(path, "BUNIT", type, &unit);
    H5Tclose(type);
    type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, fixed_utf8.size() + 1);
    H5Tset_cset(type, H5T_CSET_UTF8);
    AddHdf5Attribute(path, "FIXUTF8", type, fixed_utf8.c_str());
    H5Tclose(type);
    // An empty attribute has no value to read
    AddHdf5Attribute(path, "EMPTY", H5T_NATIVE_INT64, nullptr);

    casacore::Vector<casacore::String> headers;
    {
        Hdf5DataReader reader(path);
        ASSERT_NO_THROW(Hdf5Attributes::ReadAttributes(reader.GroupId(), headers));
    }
    std::vector<std::string> cards(headers.begin(), headers.end());
    auto has_card = [&](const std::string& card) { return std::find(cards.begin(), cards.end(), card) != cards.end(); };
    EXPECT_TRUE(has_card(padded("VARASCII= 'variable ascii'")));
    EXPECT_TRUE(has_card(padded("VARUTF8 = 'variable utf-8'")));
    EXPECT_TRUE(has_card(padded("FIXUTF8 = 'fixed utf-8'")));
    EXPECT_TRUE(has_card(std::string("OBJECT  = 'caf\xc3\xa9'") + std::string(63, ' ')));
    for (const auto& card : cards) {
        EXPECT_NE(card.rfind("EMPTY", 0), 0) << card;
        if (card != "END") {
            EXPECT_EQ(card.size(), 80) << card;
        }
    }

    // The image opens
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());
    // The micro sign must not be dropped, which would leave a valid unit of another scale
    EXPECT_EQ(loader->GetImage()->units().getName(), "\"??Jy/beam\"");
    // casacore adds these units for all images when it does not know the unit of one. Other tests expect them to be unknown.
    casacore::UnitMap::removeUser("Beam");
    casacore::UnitMap::removeUser("Pixel");
}

TEST_F(Hdf5AttributesTest, UnknownAttributeType) {
    auto path = CopyHdf5ImageToV18Format(Hdf5Images() / "noise_10px_10px.hdf5", "noise_10px_10px_v18_enum.hdf5");
    hid_t type = H5Tenum_create(H5T_NATIVE_INT);
    int value(1);
    H5Tenum_insert(type, "ONE", &value);
    AddHdf5Attribute(path, "ENUM", type, &value);
    H5Tclose(type);

    casacore::Vector<casacore::String> headers;
    Hdf5DataReader reader(path);
    try {
        Hdf5Attributes::ReadAttributes(reader.GroupId(), headers);
        FAIL() << "No error for an attribute of unknown type";
    } catch (const casacore::AipsError& err) {
        EXPECT_EQ(err.getMesg(), "HDF5 error: Unknown data type of scalar attribute ENUM");
    }
}
