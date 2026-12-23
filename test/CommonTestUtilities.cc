/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>

#include <casacore/images/Images/FITSImage.h>
#include <casacore/images/Images/PagedImage.h>
#include <casacore/images/Images/SubImage.h>
#include <lattices/Lattices/MaskedLatticeIterator.h>
#include <zlib.h>

#include "CommonTestUtilities.h"
#include "Logger/Logger.h"
#include "Util/App.h"

fs::path TestRoot() {
    std::string path_string;
    fs::path root;
    if (FindExecutablePath(path_string)) {
        root = fs::path(path_string).lexically_normal().parent_path();
    } else {
        root = fs::current_path();
    }
    return root;
}

fs::path UserDirectory() {
    return fs::path(getenv("HOME")) / CARTA_USER_FOLDER_PREFIX;
}

fs::path ImagesPath() {
    return TestRoot() / "data" / "images";
}

fs::path FitsImages() {
    return ImagesPath() / "fits";
}

fs::path CasaImages() {
    return ImagesPath() / "casa";
}

fs::path Hdf5Images() {
    return ImagesPath() / "hdf5";
}

fs::path MixedImages() {
    return ImagesPath() / "mix";
}

fs::path Issues(std::string issue) {
    return TestRoot() / "data" / "issues" / issue;
}

fs::path CopyFitsAsDouble(const fs::path& image_path) {
    auto copy_path = TestRoot() / "data" / "generated" / fmt::format("{}_double.fits", image_path.stem().string());
    fs::remove(copy_path);

    fitsfile* input(nullptr);
    fitsfile* output(nullptr);
    int status(0), bitpix(0), naxis(0), anynul(0);
    std::vector<LONGLONG> naxes(9, 1);
    fits_open_diskfile(&input, image_path.c_str(), READONLY, &status);
    fits_get_img_paramll(input, naxes.size(), &bitpix, &naxis, naxes.data(), &status);
    LONGLONG num_pixels(1);
    for (int i = 0; i < naxis; ++i) {
        num_pixels *= naxes[i];
    }

    std::vector<double> pixels(num_pixels);
    double nan_value(std::numeric_limits<double>::quiet_NaN());
    fits_read_img(input, TDOUBLE, 1, num_pixels, &nan_value, pixels.data(), &anynul, &status);

    fits_create_diskfile(&output, copy_path.c_str(), &status);
    fits_copy_header(input, output, &status);
    fits_resize_imgll(output, DOUBLE_IMG, naxis, naxes.data(), &status);
    fits_write_imgnull(output, TDOUBLE, 1, num_pixels, pixels.data(), &nan_value, &status);

    // The other HDUs as they are, such as a table of beams
    int num_hdus(0);
    fits_get_num_hdus(input, &num_hdus, &status);
    for (int hdu = 2; hdu <= num_hdus; ++hdu) {
        fits_movabs_hdu(input, hdu, nullptr, &status);
        fits_copy_hdu(input, output, 0, &status);
    }
    EXPECT_EQ(status, 0);

    int close_status(0);
    if (input) {
        fits_close_file(input, &close_status);
    }
    if (output) {
        fits_close_file(output, &close_status);
    }
    return copy_path;
}

fs::path CopyFitsAsGzip(const fs::path& image_path) {
    auto copy_path = TestRoot() / "data" / "generated" / fmt::format("{}.fits.gz", image_path.stem().string());
    fs::remove(copy_path);

    std::ifstream input(image_path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    gzFile output = gzopen(copy_path.c_str(), "wb");
    EXPECT_NE(output, nullptr);
    if (output) {
        EXPECT_EQ(gzwrite(output, bytes.data(), bytes.size()), bytes.size());
        gzclose(output);
    }
    return copy_path;
}

fs::path CopyFitsWithShape(const fs::path& image_path, int width, int height, int depth) {
    auto copy_path = TestRoot() / "data" / "generated" / fmt::format("{}_{}x{}x{}.fits", image_path.stem().string(), width, height, depth);
    fs::remove(copy_path);

    std::vector<LONGLONG> naxes = {width, height, depth};
    std::vector<float> pixels((size_t)width * height * depth);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = std::sin(0.37 * i) + 1e-6 * i;
    }

    fitsfile* input(nullptr);
    fitsfile* output(nullptr);
    int status(0);
    fits_open_diskfile(&input, image_path.c_str(), READONLY, &status);
    fits_create_diskfile(&output, copy_path.c_str(), &status);
    fits_copy_header(input, output, &status);
    fits_resize_imgll(output, FLOAT_IMG, naxes.size(), naxes.data(), &status);
    fits_write_img(output, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    EXPECT_EQ(status, 0);

    int close_status(0);
    if (input) {
        fits_close_file(input, &close_status);
    }
    if (output) {
        fits_close_file(output, &close_status);
    }
    return copy_path;
}

fs::path CopyImageWithUnit(const fs::path& image_path, const std::string& unit, bool keep_beam) {
    auto name = FluxDensityCaseLabel(unit, keep_beam);
    auto file_name = fmt::format("{}_{}{}", image_path.stem().string(), name, image_path.extension().string());
    auto copy_path = TestRoot() / "data" / "generated" / file_name;
    fs::copy_file(image_path, copy_path, fs::copy_options::overwrite_existing);
    std::vector<std::string> beam_keys = {"BMAJ", "BMIN", "BPA"};
    std::vector<std::pair<std::string, double>> cdelts = {
        {"CDELT1", -FLUX_TEST_PIXEL_ARCSEC / 3600.0}, {"CDELT2", FLUX_TEST_PIXEL_ARCSEC / 3600.0}};

    if (image_path.extension() == ".fits") {
        fitsfile* fptr = nullptr;
        int status(0);
        fits_open_file(&fptr, copy_path.c_str(), READWRITE, &status);
        fits_update_key(fptr, TSTRING, "BUNIT", (void*)unit.c_str(), nullptr, &status);
        for (auto& [key, value] : cdelts) {
            fits_update_key(fptr, TDOUBLE, key.c_str(), &value, nullptr, &status);
        }
        if (!keep_beam) {
            for (auto& key : beam_keys) {
                fits_delete_key(fptr, key.c_str(), &status);
            }
        }
        EXPECT_EQ(status, 0);
        if (fptr) {
            int close_status(0);
            fits_close_file(fptr, &close_status);
        }
    } else {
        H5::H5File file(copy_path, H5F_ACC_RDWR);
        auto group = file.openGroup("0");
        auto attribute = group.openAttribute("BUNIT");
        // BUNIT is a fixed-length string, so write a buffer of that length
        auto string_type = attribute.getStrType();
        if (string_type.isVariableStr() || unit.size() >= string_type.getSize()) {
            throw std::runtime_error(fmt::format("Cannot write unit {} to the BUNIT attribute of {}", unit, copy_path.string()));
        }
        std::vector<char> buffer(string_type.getSize(), '\0');
        unit.copy(buffer.data(), buffer.size() - 1);
        attribute.write(string_type, buffer.data());
        for (auto& [key, value] : cdelts) {
            group.openAttribute(key).write(H5::PredType::NATIVE_DOUBLE, &value);
        }
        if (!keep_beam) {
            for (auto& key : beam_keys) {
                group.removeAttr(key);
            }
        }
    }
    return copy_path;
}

std::vector<FluxDensityCase> FluxDensityCases() {
    // noise_iquv has a beam of 0.002 x 0.001 deg (7.2 x 3.6 arcsec)
    double pixel_arcsec2 = FLUX_TEST_PIXEL_ARCSEC * FLUX_TEST_PIXEL_ARCSEC;
    double beam_arcsec2 = M_PI / (4.0 * std::log(2.0)) * 7.2 * 3.6;
    double arcsec_rad = M_PI / (180.0 * 3600.0);
    double per_beam = pixel_arcsec2 / beam_arcsec2;
    double per_sr = pixel_arcsec2 * arcsec_rad * arcsec_rad;
    double nan = std::numeric_limits<double>::quiet_NaN();
    return {{"Jy/beam", true, per_beam}, {"Jy.beam-1", true, per_beam}, {"Jy/pixel", true, 1.0}, {"Jy/arcsec2", true, pixel_arcsec2},
        {"Jy.arcsec-2", true, pixel_arcsec2}, {"MJy/sr", true, per_sr}, {"Jy.sr-1", true, per_sr}, {"K", true, pixel_arcsec2},
        {"km/s", true, nan}, {"", true, nan}, {"K", false, pixel_arcsec2}, {"Jy/beam", false, nan}};
}

void PrintTo(const FluxDensityCase& flux_case, std::ostream* os) {
    *os << "unit " << flux_case.unit << (flux_case.has_beam ? ", beam" : ", no beam");
}

std::string FluxDensityCaseLabel(const std::string& unit, bool has_beam) {
    std::string name = (unit.empty() ? "no_unit" : unit) + (has_beam ? "" : "_no_beam");
    auto not_alphanumeric = [](unsigned char c) { return !std::isalnum(c); };
    std::replace_if(name.begin(), name.end(), not_alphanumeric, '_');
    return name;
}

std::string FluxDensityCaseName(const ::testing::TestParamInfo<FluxDensityCase>& info) {
    return FluxDensityCaseLabel(info.param.unit, info.param.has_beam);
}

void ExpectRelativelyNear(double actual, double expected, double tolerance, const std::string& message) {
    ASSERT_TRUE(std::isfinite(expected)) << message;
    ASSERT_NE(expected, 0.0) << message;
    EXPECT_NEAR(actual, expected, tolerance * std::fabs(expected)) << message;
}

float DataReader::ReadPointXY(hsize_t x, hsize_t y, hsize_t channel, hsize_t stokes) {
    return ReadRegion({x, y, channel, stokes}, {x + 1, y + 1, channel + 1, stokes + 1})[0];
}

std::vector<float> DataReader::ReadProfileX(hsize_t y, hsize_t channel, hsize_t stokes) {
    return ReadRegion({0, y, channel, stokes}, {_width, y + 1, channel + 1, stokes + 1});
}

std::vector<float> DataReader::ReadProfileY(hsize_t x, hsize_t channel, hsize_t stokes) {
    return ReadRegion({x, 0, channel, stokes}, {x + 1, _height, channel + 1, stokes + 1});
}

std::vector<float> DataReader::ReadXY(hsize_t channel, hsize_t stokes) {
    return ReadRegion({0, 0, channel, stokes}, {_width, _height, channel + 1, stokes + 1});
}

hsize_t DataReader::Width() {
    return _width;
}

hsize_t DataReader::Height() {
    return _height;
}

FitsDataReader::FitsDataReader(const std::string& imgpath) {
    int status(0);

    fits_open_file(&_imgfile, imgpath.c_str(), READONLY, &status);

    if (status != 0) {
        throw std::runtime_error(fmt::format("Could not open FITS file. Error status: {}", status));
    }

    int bitpix;
    fits_get_img_type(_imgfile, &bitpix, &status);

    if (status != 0) {
        throw std::runtime_error(fmt::format("Could not read image type. Error status: {}", status));
    }

    if (bitpix != -32) {
        throw std::runtime_error("Currently only supports FP32 files");
    }

    fits_get_img_dim(_imgfile, &_N, &status);

    if (status != 0) {
        throw std::runtime_error(fmt::format("Could not read image dimensions. Error status: {}", status));
    }

    if (_N < 2 || _N > 4) {
        throw std::runtime_error("Currently only supports 2D, 3D and 4D cubes");
    }

    std::vector<long> dims(_N);

    fits_get_img_size(_imgfile, _N, dims.data(), &status);

    if (status != 0) {
        throw std::runtime_error(fmt::format("Could not read image size. Error status: {}", status));
    }

    for (auto& d : dims) {
        _dims.push_back(d);
    }
    _stokes = _N == 4 ? _dims[3] : 1;
    _depth = _N >= 3 ? _dims[2] : 1;
    _height = _dims[1];
    _width = _dims[0];
}

FitsDataReader::~FitsDataReader() {
    int status(0);

    if (_imgfile) {
        fits_close_file(_imgfile, &status);
    }
}

std::vector<float> FitsDataReader::ReadRegion(std::vector<hsize_t> start, std::vector<hsize_t> end) {
    int status(0);
    std::vector<float> result;

    long fpixel[_N];
    long lpixel[_N];
    long inc[_N];
    long result_size = 1;

    for (int d = 0; d < _N; d++) {
        // Truncate or extend the first and last pixel array to the image dimensions
        // ...and convert from 0-indexing to 1-indexing
        // ...and convert end vector from exclusive to inclusive
        fpixel[d] = d < start.size() ? start[d] + 1 : 1;
        lpixel[d] = d < end.size() ? end[d] : 1;
        // Set the increment to 1
        inc[d] = 1;

        // Calculate the expected result size
        result_size *= lpixel[d] - fpixel[d] + 1;
    }

    result.resize(result_size);

    fits_read_subset(_imgfile, TFLOAT, fpixel, lpixel, inc, nullptr, result.data(), nullptr, &status);

    if (status != 0) {
        throw std::runtime_error(fmt::format("Could not read image data. Error status: {}", status));
    }

    return result;
}

Hdf5DataReader::Hdf5DataReader(const std::string& imgpath) {
    _imgfile = H5::H5File(imgpath, H5F_ACC_RDONLY);
    _group = _imgfile.openGroup("0");
    _dataset = _group.openDataSet("DATA");

    auto data_space = _dataset.getSpace();
    _N = data_space.getSimpleExtentNdims();
    _dims.resize(_N);
    data_space.getSimpleExtentDims(_dims.data(), nullptr);

    std::reverse(_dims.begin(), _dims.end());
    _stokes = _N == 4 ? _dims[3] : 1;
    _depth = _N >= 3 ? _dims[2] : 1;
    _height = _dims[1];
    _width = _dims[0];
}

std::vector<float> Hdf5DataReader::ReadRegion(std::vector<hsize_t> start, std::vector<hsize_t> end) {
    std::vector<float> result;
    std::vector<hsize_t> h5_start;
    std::vector<hsize_t> h5_count;
    hsize_t result_size = 1;

    for (int d = 0; d < _N; d++) {
        // Calculate the expected result size
        h5_start.insert(h5_start.begin(), d < start.size() ? start[d] : 0);
        h5_count.insert(h5_count.begin(), d < start.size() ? end[d] - start[d] : 1);
        result_size *= end[d] - start[d];
    }

    result.resize(result_size);
    H5::DataSpace mem_space(1, &result_size);

    auto file_space = _dataset.getSpace();
    file_space.selectHyperslab(H5S_SELECT_SET, h5_count.data(), h5_start.data());
    _dataset.read(result.data(), H5::PredType::NATIVE_FLOAT, mem_space, file_space);

    return result;
}

hid_t Hdf5DataReader::GroupId() {
    return _group.getId();
}

CartaEnvironment::~CartaEnvironment() {}

void CartaEnvironment::SetUp() {
    // create directory for generated images
    fs::create_directory(TestRoot() / "data" / "generated");
}

void CartaEnvironment::TearDown() {
    // delete directory of generated images
    fs::remove_all(TestRoot() / "data" / "generated");
}

bool OpenImage(std::shared_ptr<casacore::ImageInterface<float>>& image, const std::string& filename, uInt hdu_num) {
    bool image_ok(false);
    try {
        casacore::ImageOpener::ImageTypes image_types = casacore::ImageOpener::imageType(filename);
        switch (image_types) {
            case casacore::ImageOpener::AIPSPP:
                image = std::make_shared<casacore::PagedImage<float>>(filename);
                image_ok = true;
                break;
            case casacore::ImageOpener::FITS:
                image = std::make_shared<casacore::FITSImage>(filename, 0, hdu_num);
                image_ok = true;
                break;
            default:
                spdlog::error("Unsupported file type: {}", image_types);
                break;
        }
    } catch (const casacore::AipsError& x) {
        spdlog::error("Error on opening the file: {}", x.getMesg());
    }
    return image_ok;
}

void GetImageData(std::vector<float>& data, std::shared_ptr<const casacore::ImageInterface<float>> image, int stokes, AxisRange z_range,
    AxisRange x_range, AxisRange y_range) {
    // Get spectral and stokes indices
    casacore::CoordinateSystem coord_sys = image->coordinates();
    int spectral_axis = coord_sys.spectralAxisNumber();
    if (spectral_axis < 0 && image->ndim() > 2) {
        spectral_axis = 2; // assume spectral axis
    }
    int stokes_axis = coord_sys.polarizationAxisNumber();
    if (stokes_axis < 0 && image->ndim() > 3) {
        stokes_axis = 3; // assume stokes axis
    }

    // Get a slicer
    casacore::IPosition start(image->shape().size());
    start = 0;
    casacore::IPosition end(image->shape());
    end -= 1;

    auto x_axis_size = image->shape()[0];
    auto y_axis_size = image->shape()[1];

    // Set x range
    if ((x_range.from >= 0) && (x_range.from < x_axis_size) && (x_range.to >= 0) && (x_range.to < x_axis_size) &&
        (x_range.from <= x_range.to)) {
        start(0) = x_range.from;
        end(0) = x_range.to;
    } else {
        start(0) = 0;
        end(0) = x_axis_size - 1;
    }

    // Set y range
    if ((y_range.from >= 0) && (y_range.from < y_axis_size) && (y_range.to >= 0) && (y_range.to < y_axis_size) &&
        (y_range.from <= y_range.to)) {
        start(1) = y_range.from;
        end(1) = y_range.to;
    } else {
        start(1) = 0;
        end(1) = y_axis_size - 1;
    }

    // Set z range
    if (spectral_axis >= 0) {
        auto z_axis_size = image->shape()[spectral_axis];
        if ((z_range.from >= 0) && (z_range.from < z_axis_size) && (z_range.to >= 0) && (z_range.to < z_axis_size) &&
            (z_range.from <= z_range.to)) {
            start(spectral_axis) = z_range.from;
            end(spectral_axis) = z_range.to;
        } else {
            start(spectral_axis) = 0;
            end(spectral_axis) = z_axis_size - 1;
        }
    }

    // Set stokes range
    if (stokes_axis >= 0) {
        auto stokes_axis_size = image->shape()[stokes_axis];
        if ((stokes >= 0) && (stokes < stokes_axis_size)) {
            start(stokes_axis) = stokes;
            end(stokes_axis) = stokes;
        } else {
            spdlog::error("Invalid stokes: {}", stokes);
            return;
        }
    }

    // Get image data
    casacore::Slicer section(start, end, casacore::Slicer::endIsLast);
    data.resize(section.length().product());
    casacore::Array<float> tmp(section.length(), data.data(), casacore::StorageInitPolicy::SHARE);
    casacore::SubImage<float> sub_image(*image, section);
    casacore::RO_MaskedLatticeIterator<float> lattice_iter(sub_image);

    for (lattice_iter.reset(); !lattice_iter.atEnd(); ++lattice_iter) {
        casacore::Array<float> cursor_data = lattice_iter.cursor();
        if (image->isMasked()) {
            casacore::Array<float> masked_data(cursor_data);
            const casacore::Array<bool> cursor_mask = lattice_iter.getMask();
            bool del_mask_ptr;
            const bool* cursor_mask_ptr = cursor_mask.getStorage(del_mask_ptr);
            bool del_data_ptr;
            float* masked_data_ptr = masked_data.getStorage(del_data_ptr);
            for (size_t i = 0; i < cursor_data.nelements(); ++i) {
                if (!cursor_mask_ptr[i]) {
                    masked_data_ptr[i] = NAN;
                }
            }
            cursor_mask.freeStorage(cursor_mask_ptr, del_mask_ptr);
            masked_data.putStorage(masked_data_ptr, del_data_ptr);
        }
        casacore::IPosition cursor_shape(lattice_iter.cursorShape());
        casacore::IPosition cursor_position(lattice_iter.position());
        casacore::Slicer cursor_slicer(cursor_position, cursor_shape);
        tmp(cursor_slicer) = cursor_data;
    }
}

std::vector<float> GetSpatialProfileValues(const CARTA::SpatialProfile& profile) {
    std::string buffer = profile.raw_values_fp32();
    std::vector<float> values(buffer.size() / sizeof(float));
    memcpy(values.data(), buffer.data(), buffer.size());
    return values;
}

void CmpSpatialProfiles(
    const std::vector<CARTA::SpatialProfileData>& data_vec, const std::pair<std::vector<float>, std::vector<float>>& data_profiles) {
    EXPECT_EQ(data_vec.size(), 1);
    for (const auto& data : data_vec) {
        CmpVectors<float>(GetSpatialProfileValues(data.profiles(0)), data_profiles.first);
        CmpVectors<float>(GetSpatialProfileValues(data.profiles(1)), data_profiles.second);
    }
}

bool CmpHistograms(const carta::Histogram& hist1, const carta::Histogram& hist2) {
    if (hist1.GetNbins() != hist2.GetNbins()) {
        return false;
    }
    if (fabs(hist1.GetMinVal() - hist2.GetMinVal()) > std::numeric_limits<float>::epsilon()) {
        return false;
    }
    if (fabs(hist1.GetMaxVal() - hist2.GetMaxVal()) > std::numeric_limits<float>::epsilon()) {
        return false;
    }

    for (auto i = 0; i < hist1.GetNbins(); i++) {
        auto bin_a = hist1.GetHistogramBins()[i];
        auto bin_b = hist2.GetHistogramBins()[i];
        if (bin_a != bin_b) {
            return false;
        }
    }

    return true;
}
