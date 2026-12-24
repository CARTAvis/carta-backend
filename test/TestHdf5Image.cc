/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <unordered_set>

#include <gtest/gtest.h>

#include "FileList/FileExtInfoLoader.h"
#include "ImageData/FileLoader.h"
#include "src/Frame/Frame.h"

#include "CommonTestUtilities.h"

using namespace carta;

// Allows testing of protected methods in Frame without polluting the original class
class TestFrame : public Frame {
public:
    TestFrame(uint32_t session_id, std::shared_ptr<carta::FileLoader> loader, const std::string& hdu, int default_z = DEFAULT_Z)
        : Frame(session_id, loader, hdu, default_z) {}
    FRIEND_TEST(Hdf5ImageTest, ExampleFriendTest);
};

class Hdf5ImageTest : public ::testing::Test {};

TEST_F(Hdf5ImageTest, BasicLoadingTest) {
    auto path = Hdf5Images() / "10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    EXPECT_NE(loader.get(), nullptr);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_NE(frame.get(), nullptr);
    EXPECT_TRUE(frame->IsValid());
}

TEST_F(Hdf5ImageTest, ExampleFriendTest) {
    auto path = Hdf5Images() / "10x10.hdf5";
    // TestFrame used instead of Frame if access to protected values is required
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<TestFrame> frame(new TestFrame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());
    EXPECT_TRUE(frame->_open_image_error.empty());
}

TEST_F(Hdf5ImageTest, CorrectShape2dImage) {
    auto path = Hdf5Images() / "10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 2);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(frame->Depth(), 1);
    EXPECT_EQ(frame->NumStokes(), 1);
}

TEST_F(Hdf5ImageTest, CorrectShape3dImage) {
    auto path = Hdf5Images() / "10x10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 3);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 10);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), -1);
}

TEST_F(Hdf5ImageTest, CorrectShapeDegenerate3dImages) {
    auto path = Hdf5Images() / "10x10x10x1.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 10);
    EXPECT_EQ(shape[3], 1);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), 3);

    // CASA-generated images often have spectral and Stokes axes swapped
    path = Hdf5Images() / "10x10x1x10.hdf5";
    loader = carta::FileLoader::GetLoader(path);
    frame.reset(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 1);
    EXPECT_EQ(shape[3], 10);
    EXPECT_EQ(frame->Depth(), 10);
    EXPECT_EQ(frame->NumStokes(), 1);
    EXPECT_EQ(frame->StokesAxis(), 2);
}

TEST_F(Hdf5ImageTest, CorrectShape4dImages) {
    auto path = Hdf5Images() / "10x10x5x2.hdf5";
    auto loader = carta::FileLoader::GetLoader(path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    auto shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 5);
    EXPECT_EQ(shape[3], 2);
    EXPECT_EQ(frame->Depth(), 5);
    EXPECT_EQ(frame->NumStokes(), 2);
    EXPECT_EQ(frame->StokesAxis(), 3);

    // CASA-generated images often have spectral and Stokes axes swapped
    path = Hdf5Images() / "10x10x2x5.hdf5";
    loader = carta::FileLoader::GetLoader(path);
    frame.reset(new Frame(0, loader, "0"));
    EXPECT_TRUE(frame->IsValid());

    shape = frame->ImageShape();
    EXPECT_EQ(shape.size(), 4);
    EXPECT_EQ(shape[0], 10);
    EXPECT_EQ(shape[1], 10);
    EXPECT_EQ(shape[2], 2);
    EXPECT_EQ(shape[3], 5);
    EXPECT_EQ(frame->Depth(), 5);
    EXPECT_EQ(frame->NumStokes(), 2);
    EXPECT_EQ(frame->StokesAxis(), 2);
}

// Adds string attributes to group "0" of an HDF5 image
static void AddStringAttributes(
    const fs::path& path, const std::vector<std::pair<std::string, std::string>>& attributes, H5T_cset_t character_set = H5T_CSET_ASCII) {
    for (const auto& [name, value] : attributes) {
        hid_t type = H5Tcopy(H5T_C_S1);
        H5Tset_size(type, value.size() + 1);
        H5Tset_cset(type, character_set);
        try {
            AddHdf5Attribute(path, name, type, value.c_str());
        } catch (...) {
            H5Tclose(type);
            throw;
        }
        H5Tclose(type);
    }
}

// Pads the value of a string attribute of group 0 with spaces to 80 bytes, keeping its type
static void PadStringAttribute(const fs::path& path, const std::string& name) {
    hid_t file = H5Fopen(path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
    hid_t group = (file >= 0) ? H5Gopen2(file, "0", H5P_DEFAULT) : -1;
    hid_t attribute = (group >= 0) ? H5Aopen(group, name.c_str(), H5P_DEFAULT) : -1;
    hid_t type = (attribute >= 0) ? H5Aget_type(attribute) : -1;
    herr_t status(-1);
    if (type >= 0 && H5Tget_size(type) > 80) {
        std::vector<char> value(H5Tget_size(type), '\0');
        if (H5Aread(attribute, type, value.data()) >= 0) {
            std::fill(value.begin() + strlen(value.data()), value.begin() + 80, ' ');
            value[80] = '\0';
            status = H5Awrite(attribute, type, value.data());
        }
    }
    for (auto [id, close] :
        {std::pair{type, H5Tclose}, std::pair{attribute, H5Aclose}, std::pair{group, H5Gclose}, std::pair{file, H5Fclose}}) {
        if (id >= 0) {
            close(id);
        }
    }
    ASSERT_GE(status, 0) << "Cannot pad " << name << " in " << path;
}

static int AttributesWithoutCreationOrder(const fs::path& path) {
    Hdf5DataReader reader(path);
    return CountAttributesWithoutCreationOrder(reader.GroupId());
}

TEST_F(Hdf5ImageTest, OpensWithoutAttributeCreationOrder) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto copy_path = CopyHdf5ImageToV18Format(source_path, "noise_10px_10px_v18_image.hdf5");
    ASSERT_GT(AttributesWithoutCreationOrder(copy_path), 0);

    // Open another image first: the backend crashed then, instead of failing (#1732)
    auto source_loader = carta::FileLoader::GetLoader(source_path);
    std::unique_ptr<Frame> source_frame(new Frame(0, source_loader, "0"));
    ASSERT_TRUE(source_frame->IsValid());

    auto copy_loader = carta::FileLoader::GetLoader(copy_path);
    std::unique_ptr<Frame> copy_frame(new Frame(0, copy_loader, "0"));
    ASSERT_TRUE(copy_frame->IsValid());

    auto source_csys = source_frame->CoordinateSystem();
    auto copy_csys = copy_frame->CoordinateSystem();
    EXPECT_EQ(copy_frame->ImageShape(), source_frame->ImageShape());
    EXPECT_TRUE(allNear(copy_csys->referenceValue(), source_csys->referenceValue(), 1e-12));
    EXPECT_TRUE(allNear(copy_csys->increment(), source_csys->increment(), 1e-12));
    EXPECT_TRUE(allEQ(copy_csys->worldAxisNames(), source_csys->worldAxisNames()));
}

TEST_F(Hdf5ImageTest, StokesWithoutAttributeCreationOrder) {
    auto source_path = Hdf5Images() / "noise_iquv.hdf5";
    auto copy_path = CopyHdf5ImageToV18Format(source_path, "noise_iquv_v18.hdf5");
    ASSERT_GT(AttributesWithoutCreationOrder(copy_path), 0);

    // The file info sets the Stokes values of the loader from CRVAL, CRPIX and CDELT of the Stokes axis
    std::vector<int> indices[2];
    for (auto path : {source_path, copy_path}) {
        auto loader = carta::FileLoader::GetLoader(path);
        FileExtInfoLoader ext_info_loader(loader);
        CARTA::FileInfoExtended file_info;
        std::string message;
        ASSERT_TRUE(ext_info_loader.FillFileExtInfo(file_info, path, "0", message)) << message;
        std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
        ASSERT_TRUE(frame->IsValid());
        for (auto stokes :
            {CARTA::PolarizationType::I, CARTA::PolarizationType::Q, CARTA::PolarizationType::U, CARTA::PolarizationType::V}) {
            int index;
            ASSERT_TRUE(loader->GetStokesTypeIndex(stokes, index)) << path << " " << stokes;
            indices[path == copy_path].push_back(index);
        }
    }
    EXPECT_EQ(indices[0], std::vector<int>({0, 1, 2, 3}));
    EXPECT_EQ(indices[1], indices[0]);
}

TEST_F(Hdf5ImageTest, DateWithoutAttributeCreationOrder) {
    auto copy_path = CopyHdf5ImageToV18Format(Hdf5Images() / "noise_10px_10px.hdf5", "noise_10px_10px_v18_date.hdf5");
    // DATE-OBS sorts after DATE by name
    AddStringAttributes(copy_path, {{"DATE", "2026-01-02T03:04:05"}, {"DATE-OBS", "2000-01-01T00:00:00"}});
    ASSERT_GT(AttributesWithoutCreationOrder(copy_path), 0);

    auto loader = carta::FileLoader::GetLoader(copy_path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    ASSERT_TRUE(frame->IsValid());
    auto misc_info = loader->GetImage()->miscInfo();
    ASSERT_TRUE(misc_info.isDefined("h5date"));
    EXPECT_EQ(misc_info.asString("h5date"), "2026-01-02T03:04:05");
}

TEST_F(Hdf5ImageTest, Hdf5DateBeforeDate) {
    // With a valid creation order, so that HDF5_DATE comes before DATE
    fs::create_directory(TestRoot() / "data" / "generated");
    auto copy_path = TestRoot() / "data" / "generated" / "noise_10px_10px_hdf5_date.hdf5";
    fs::copy_file(Hdf5Images() / "noise_10px_10px.hdf5", copy_path, fs::copy_options::overwrite_existing);
    AddStringAttributes(copy_path, {{"HDF5_DATE", "2026-01-02T03:04:05"}, {"DATE", "2000-01-01T00:00:00"}});
    ASSERT_EQ(AttributesWithoutCreationOrder(copy_path), 0);

    auto loader = carta::FileLoader::GetLoader(copy_path);
    std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
    ASSERT_TRUE(frame->IsValid());
    auto misc_info = loader->GetImage()->miscInfo();
    ASSERT_TRUE(misc_info.isDefined("h5date"));
    EXPECT_EQ(misc_info.asString("h5date"), "2026-01-02T03:04:05");
}

TEST_F(Hdf5ImageTest, LongHeaderCardWithoutAttributeCreationOrder) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto copy_path = CopyHdf5ImageToV18Format(source_path, "noise_10px_10px_v18_long.hdf5");
    // A card of more than 80 characters, whose second 80 characters look like a card
    std::string object = std::string(69, 'x') + fmt::format("{:<80}", "CRPIX1  = 30");
    AddStringAttributes(copy_path, {{"OBJECT", object}});
    ASSERT_GT(AttributesWithoutCreationOrder(copy_path), 0);

    auto source_loader = carta::FileLoader::GetLoader(source_path);
    std::unique_ptr<Frame> source_frame(new Frame(0, source_loader, "0"));
    ASSERT_TRUE(source_frame->IsValid());
    auto copy_loader = carta::FileLoader::GetLoader(copy_path);
    std::unique_ptr<Frame> copy_frame(new Frame(0, copy_loader, "0"));
    ASSERT_TRUE(copy_frame->IsValid());
    EXPECT_TRUE(allNear(copy_frame->CoordinateSystem()->referencePixel(), source_frame->CoordinateSystem()->referencePixel(), 1e-12));
    EXPECT_TRUE(allNear(copy_frame->CoordinateSystem()->linearTransform(), source_frame->CoordinateSystem()->linearTransform(), 1e-12));

    // The file info still shows the whole value
    FileExtInfoLoader ext_info_loader(copy_loader);
    CARTA::FileInfoExtended file_info;
    std::string message;
    ASSERT_TRUE(ext_info_loader.FillFileExtInfo(file_info, copy_path, "0", message)) << message;
    bool found_object(false);
    for (const auto& entry : file_info.header_entries()) {
        if (entry.name() == "OBJECT") {
            found_object = true;
            // Without the trailing spaces, as for any FITS string
            EXPECT_EQ(entry.value(), object.substr(0, object.find_last_not_of(' ') + 1));
        }
    }
    EXPECT_TRUE(found_object);
}

TEST_F(Hdf5ImageTest, StringValuesPaddedWithSpaces) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto source_loader = carta::FileLoader::GetLoader(source_path);
    std::unique_ptr<Frame> source_frame(new Frame(0, source_loader, "0"));
    ASSERT_TRUE(source_frame->IsValid());
    const auto unit = source_loader->GetImage()->units().getName();
    const auto axis_names = source_frame->CoordinateSystem()->worldAxisNames();
    ASSERT_EQ(unit, "Jy/pixel");

    for (const std::string name : {"BUNIT", "CTYPE1", "CTYPE2"}) {
        auto copy_path = TestRoot() / "data" / "generated" / fmt::format("noise_10px_10px_padded_{}.hdf5", name);
        fs::create_directory(copy_path.parent_path());
        fs::copy_file(source_path, copy_path, fs::copy_options::overwrite_existing);
        PadStringAttribute(copy_path, name);

        auto loader = carta::FileLoader::GetLoader(copy_path);
        std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
        ASSERT_TRUE(frame->IsValid()) << name;
        EXPECT_EQ(loader->GetImage()->units().getName(), unit) << name;
        EXPECT_TRUE(allEQ(frame->CoordinateSystem()->worldAxisNames(), axis_names)) << name;
    }
}

TEST_F(Hdf5ImageTest, NonAsciiStringKeepsOtherHeaders) {
    auto source_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto ordered_path = TestRoot() / "data" / "generated" / "noise_10px_10px_non_ascii.hdf5";
    fs::create_directory(ordered_path.parent_path());
    fs::copy_file(source_path, ordered_path, fs::copy_options::overwrite_existing);
    auto unordered_path = CopyHdf5ImageToV18Format(source_path, "noise_10px_10px_v18_non_ascii.hdf5");

    for (const auto& path : {ordered_path, unordered_path}) {
        // Characters of more than one byte, and a line break
        AddStringAttributes(path, {{"AUTHOR", "Jos\xc3\xa9"}, {"OBJECT", "caf\xc3\xa9"}, {"OBSERVER", "a\nb"}}, H5T_CSET_UTF8);
        for (const auto& [name, value] : {std::pair{"BMAJ", 0.01}, std::pair{"BMIN", 0.005}, std::pair{"BPA", 10.0}}) {
            AddHdf5Attribute(path, name, H5T_NATIVE_DOUBLE, &value);
        }
        AddStringAttributes(path, {{"TELESCOP", "ALMA"}});

        auto loader = carta::FileLoader::GetLoader(path);
        std::unique_ptr<Frame> frame(new Frame(0, loader, "0"));
        ASSERT_TRUE(frame->IsValid()) << path;
        auto image = loader->GetImage();
        EXPECT_TRUE(image->imageInfo().hasBeam()) << path;
        EXPECT_EQ(image->units().getName(), "Jy/pixel") << path;
        EXPECT_EQ(image->coordinates().obsInfo().telescope(), "ALMA") << path;
        EXPECT_EQ(image->coordinates().worldAxisNames()(0), "Right Ascension") << path;

        // The file info still shows the value of the file
        FileExtInfoLoader ext_info_loader(loader);
        CARTA::FileInfoExtended file_info;
        std::string message;
        ASSERT_TRUE(ext_info_loader.FillFileExtInfo(file_info, path, "0", message)) << message;
        std::string object;
        for (const auto& entry : file_info.header_entries()) {
            if (entry.name() == "OBJECT") {
                object = entry.value();
            }
        }
        EXPECT_EQ(object, "caf\xc3\xa9") << path;
    }
}
