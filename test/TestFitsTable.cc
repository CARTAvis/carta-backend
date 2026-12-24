/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <gtest/gtest.h>

#include <numeric>

#include "CommonTestUtilities.h"
#include "Table/Table.h"
#include "Table/TableController.h"

using namespace carta;

fs::path FitsTables() {
    return TestRoot() / "data" / "tables" / "fits";
}

class FitsTableTest : public ::testing::Test {};

TEST_F(FitsTableTest, ParseIvoaExampleHeaderOnly) {
    Table table(FitsTables() / "ivoa_example.fits", true);
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 0);
}

TEST_F(FitsTableTest, ParseIvoaExample) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 3);
}

TEST_F(FitsTableTest, CorrectFieldCount) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumColumns(), 8);
}

TEST_F(FitsTableTest, CorrectFieldNames) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_EQ(table[0]->name, "RA");
    EXPECT_EQ(table[1]->name, "Dec");
    EXPECT_EQ(table[2]->name, "Name");
    EXPECT_EQ(table[3]->name, "RVel");
    EXPECT_EQ(table[4]->name, "e_RVel");
    EXPECT_EQ(table[5]->name, "R");
    EXPECT_EQ(table[6]->name, "BooleanField");
    EXPECT_EQ(table[7]->name, "SingleCharField");
}

TEST_F(FitsTableTest, CorrectFieldUnits) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_EQ(table[0]->unit, "deg");
    EXPECT_EQ(table[1]->unit, "deg");
    EXPECT_TRUE(table[2]->unit.empty());
    EXPECT_EQ(table[3]->unit, "km/s");
    EXPECT_EQ(table[4]->unit, "km/s");
    EXPECT_EQ(table[5]->unit, "Mpc");
    EXPECT_TRUE(table[6]->unit.empty());
    EXPECT_TRUE(table[7]->unit.empty());
}

TEST_F(FitsTableTest, CorrectFieldTypes) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_EQ(table[0]->data_type, CARTA::Float);
    EXPECT_EQ(table[1]->data_type, CARTA::Float);
    EXPECT_EQ(table[2]->data_type, CARTA::String);
    EXPECT_EQ(table[3]->data_type, CARTA::Int32);
    EXPECT_EQ(table[4]->data_type, CARTA::Int16);
    EXPECT_EQ(table[5]->data_type, CARTA::Float);
    EXPECT_EQ(table[6]->data_type, CARTA::Bool);
    EXPECT_EQ(table[7]->data_type, CARTA::String);
}

TEST_F(FitsTableTest, CorrectFieldSizes) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_EQ(table[0]->data_type_size, 4);
    EXPECT_EQ(table[1]->data_type_size, 4);
    EXPECT_EQ(table[2]->data_type_size, 6);
    EXPECT_EQ(table[3]->data_type_size, 4);
    EXPECT_EQ(table[4]->data_type_size, 2);
    EXPECT_EQ(table[5]->data_type_size, 4);
}

TEST_F(FitsTableTest, CorrectNameLookups) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_EQ(table["RA"]->name, "RA");
    EXPECT_EQ(table["Dec"]->name, "Dec");
    EXPECT_EQ(table["Name"]->name, "Name");
    EXPECT_EQ(table["RVel"]->name, "RVel");
    EXPECT_EQ(table["e_RVel"]->name, "e_RVel");
    EXPECT_EQ(table["R"]->name, "R");
    EXPECT_EQ(table["dummy"], nullptr);
    EXPECT_EQ(table[""], nullptr);
}

TEST_F(FitsTableTest, CorrectColumnTypes) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_NE(DataColumn<float>::TryCast(table["RA"]), nullptr);
    EXPECT_EQ(DataColumn<double>::TryCast(table["RA"]), nullptr);

    EXPECT_NE(DataColumn<std::string>::TryCast(table["Name"]), nullptr);
    EXPECT_EQ(DataColumn<int>::TryCast(table["Name"]), nullptr);

    EXPECT_NE(DataColumn<int>::TryCast(table["RVel"]), nullptr);
    EXPECT_EQ(DataColumn<std::string>::TryCast(table["RVel"]), nullptr);

    EXPECT_NE(DataColumn<int16_t>::TryCast(table["e_RVel"]), nullptr);
    EXPECT_EQ(DataColumn<int>::TryCast(table["e_RVel"]), nullptr);
}

TEST_F(FitsTableTest, CorrectDataValues) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto& col1_vals = DataColumn<float>::TryCast(table["RA"])->entries;
    EXPECT_EQ(col1_vals.size(), 3);
    EXPECT_FLOAT_EQ(col1_vals[0], 10.68f);
    EXPECT_FLOAT_EQ(col1_vals[1], 287.43f);

    auto& col2_vals = DataColumn<float>::TryCast(table["Dec"])->entries;
    EXPECT_EQ(col2_vals.size(), 3);
    EXPECT_FLOAT_EQ(col2_vals[0], 41.27f);
    EXPECT_FLOAT_EQ(col2_vals[1], -63.85f);

    auto& col3_vals = DataColumn<std::string>::TryCast(table["Name"])->entries;
    EXPECT_EQ(col3_vals.size(), 3);
    EXPECT_EQ(col3_vals[0], "N 224");
    EXPECT_EQ(col3_vals[1], "N 6744");

    auto& col5_vals = DataColumn<int16_t>::TryCast(table["e_RVel"])->entries;
    EXPECT_EQ(col5_vals.size(), 3);
    EXPECT_EQ(col5_vals[0], 5);
    EXPECT_EQ(col5_vals[1], 6);
}

TEST_F(FitsTableTest, FailOnWrongFilterType) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_FALSE(table.View().StringFilter(table["dummy"], "N 224"));
    EXPECT_FALSE(table.View().StringFilter(table["RA"], "N 224"));

    EXPECT_FALSE(table.View().NumericFilter(table["dummy"], CARTA::RangeClosed, 0, 100));
    EXPECT_FALSE(table.View().NumericFilter(table["Name"], CARTA::RangeClosed, 0, 100));
}

TEST_F(FitsTableTest, PassOnCorrectFilterType) {
    Table table(FitsTables() / "ivoa_example.fits");
    EXPECT_TRUE(table.View().StringFilter(table["Name"], "N 224"));
    EXPECT_TRUE(table.View().NumericFilter(table["RA"], CARTA::RangeClosed, 0, 100));
}

TEST_F(FitsTableTest, CaseSensitiveStringFilter) {
    Table table(FitsTables() / "ivoa_example.fits");
    auto view = table.View();
    view.StringFilter(table["Name"], "N 224");
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["Name"], "n 224");
    EXPECT_EQ(view.NumRows(), 0);
    view.StringFilter(table["Name"], "N 598");
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(FitsTableTest, CaseInsensitiveStringFilter) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    view.StringFilter(table["Name"], "N 224", true);
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["Name"], "n 224", true);
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["Name"], "N 598", true);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(FitsTableTest, FailFilterExtractMistypedValues) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    auto double_vals = view.Values<double>(table["RA"]);
    EXPECT_TRUE(double_vals.empty());
    auto string_vals = view.Values<std::string>(table["RA"]);
    EXPECT_TRUE(string_vals.empty());

    view.StringFilter(table["Name"], "N 6744");
    auto float_vals = view.Values<float>(table["Name"]);
    EXPECT_TRUE(float_vals.empty());
}

TEST_F(FitsTableTest, FilterExtractValues) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::GreaterOrEqual, 10);
    auto string_vals = view.Values<std::string>(table["Name"]);
    EXPECT_EQ(string_vals.size(), 3);
    EXPECT_EQ(string_vals[0], "N 224");

    view.StringFilter(table["Name"], "N 6744");
    auto float_vals = view.Values<float>(table["RA"]);
    EXPECT_EQ(float_vals.size(), 1);
    EXPECT_FLOAT_EQ(float_vals[0], 287.43f);
}

TEST_F(FitsTableTest, NumericFilterEqual) {
    Table table(FitsTables() / "ivoa_example.fits");
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::Equal, 287.43);
    EXPECT_EQ(view.NumRows(), 1);
    view.Reset();
    view.NumericFilter(table["e_RVel"], CARTA::Equal, 3);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(FitsTableTest, NumericFilterNotEqual) {
    Table table(FitsTables() / "ivoa_example.fits");
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::NotEqual, 287.43);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["e_RVel"], CARTA::NotEqual, 3);
    EXPECT_EQ(view.NumRows(), 2);
}

TEST_F(FitsTableTest, NumericFilterGreater) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::GreaterOrEqual, 10);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["RA"], CARTA::GreaterOrEqual, 11);
    EXPECT_EQ(view.NumRows(), 2);
    view.NumericFilter(table["RA"], CARTA::GreaterOrEqual, 300);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(FitsTableTest, NumericFilterLesser) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::LessorOrEqual, 300);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["RA"], CARTA::LessorOrEqual, 11);
    EXPECT_EQ(view.NumRows(), 1);
    view.NumericFilter(table["RA"], CARTA::LessorOrEqual, 10);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(FitsTableTest, NumericFilterRange) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::RangeClosed, 10, 300);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["RA"], CARTA::RangeClosed, 11, 300);
    EXPECT_EQ(view.NumRows(), 2);
    view.NumericFilter(table["RA"], CARTA::RangeClosed, 11, 14);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(FitsTableTest, BooleanFilterEqual) {
    Table table(FitsTables() / "ivoa_example.fits");
    auto view = table.View();
    view.NumericFilter(table["BooleanField"], CARTA::Equal, 1);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["BooleanField"], CARTA::Equal, 0);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(FitsTableTest, BooleanFilterNotEqual) {
    Table table(FitsTables() / "ivoa_example.fits");
    auto view = table.View();
    view.NumericFilter(table["BooleanField"], CARTA::NotEqual, 0);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["BooleanField"], CARTA::NotEqual, 1);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(FitsTableTest, FailSortMissingColummn) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    EXPECT_FALSE(view.SortByColumn(nullptr));
}

TEST_F(FitsTableTest, SortNumericAscending) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["RA"]));
    auto vals = view.Values<float>(table["RA"]);
    EXPECT_FLOAT_EQ(vals[0], 10.68f);
    EXPECT_FLOAT_EQ(vals[1], 23.48f);
    EXPECT_FLOAT_EQ(vals[2], 287.43f);
}

TEST_F(FitsTableTest, SortNumericDescending) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["RA"], false));
    auto vals = view.Values<float>(table["RA"]);
    EXPECT_FLOAT_EQ(vals[0], 287.43f);
    EXPECT_FLOAT_EQ(vals[1], 23.48f);
    EXPECT_FLOAT_EQ(vals[2], 10.68f);
}

TEST_F(FitsTableTest, SortNumericSubset) {
    Table table(FitsTables() / "ivoa_example.fits");

    // Ascending sort
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::RangeClosed, 11, 300);
    EXPECT_TRUE(view.SortByColumn(table["RA"]));
    auto vals = view.Values<float>(table["RA"]);
    EXPECT_FLOAT_EQ(vals[0], 23.48f);
    EXPECT_FLOAT_EQ(vals[1], 287.43f);
}

TEST_F(FitsTableTest, SortStringAscending) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["Name"]));
    auto vals = view.Values<std::string>(table["Name"]);
    EXPECT_EQ(vals[0], "N 224");
    EXPECT_EQ(vals[1], "N 598");
    EXPECT_EQ(vals[2], "N 6744");
}

TEST_F(FitsTableTest, SortStringDescending) {
    Table table(FitsTables() / "ivoa_example.fits");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["Name"], false));
    auto vals = view.Values<std::string>(table["Name"]);
    EXPECT_EQ(vals[0], "N 6744");
    EXPECT_EQ(vals[1], "N 598");
    EXPECT_EQ(vals[2], "N 224");
}

TEST_F(FitsTableTest, SortStringSubset) {
    Table table(FitsTables() / "ivoa_example.fits");

    // Ascending sort
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::RangeClosed, 11, 300);
    EXPECT_TRUE(view.SortByColumn(table["Name"]));
    auto vals = view.Values<std::string>(table["Name"]);
    EXPECT_EQ(vals[0], "N 598");
    EXPECT_EQ(vals[1], "N 6744");
}

TEST_F(FitsTableTest, ParseArrayFile) {
    Table table(FitsTables() / "array_types.fits");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 3);
}

TEST_F(FitsTableTest, IgnoreArrayTypes) {
    Table table(FitsTables() / "array_types.fits");
    EXPECT_EQ(table["FixedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["BoundedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["UnboundedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["FixedArray2D"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["BoundedArray2D"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["UnboundedArray2D"]->data_type, CARTA::UnsupportedType);
}

TEST_F(FitsTableTest, CorrectScalarData) {
    Table table(FitsTables() / "array_types.fits");
    auto& scalar1_vals = DataColumn<float>::TryCast(table["Scalar1"])->entries;
    auto& scalar2_vals = DataColumn<float>::TryCast(table["Scalar2"])->entries;
    EXPECT_FLOAT_EQ(scalar1_vals[0], 1.0f);
    EXPECT_FLOAT_EQ(scalar1_vals[1], 2.0f);
    EXPECT_FLOAT_EQ(scalar1_vals[2], 3.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[0], 2.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[1], 4.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[2], 6.0f);
}

TEST_F(FitsTableTest, ColumnsAfterBitOrVariableLengthColumn) {
    for (std::string format : {"12X", "1PE", "1PJ", "1PA", "1QE", "1QM"}) {
        SCOPED_TRACE(format);
        auto path = TestRoot() / "data" / "generated" / fmt::format("table_{}.fits", format);
        const char* names[] = {"Skipped", "RA"};
        const char* formats[] = {format.c_str(), "1D"};
        std::vector<double> ra = {150.1, 150.2, 150.3};

        fitsfile* fptr = nullptr;
        int status(0);
        fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
        fits_create_tbl(fptr, BINARY_TBL, ra.size(), 2, const_cast<char**>(names), const_cast<char**>(formats), nullptr, "TABLE", &status);
        fits_write_col(fptr, TDOUBLE, 2, 1, 1, ra.size(), ra.data(), &status);
        fits_close_file(fptr, &status);
        ASSERT_EQ(status, 0);

        Table table(path);
        ASSERT_TRUE(table.IsValid());
        EXPECT_EQ(table["Skipped"]->data_type, CARTA::UnsupportedType);
        auto ra_column = DataColumn<double>::TryCast(table["RA"]);
        ASSERT_NE(ra_column, nullptr);
        EXPECT_EQ(ra_column->entries, ra);
    }
}

TEST_F(FitsTableTest, ColumnsOutsideRowAreUnsupported) {
    // The repeat counts of the second case overflow, so that the row seems to be 8 bytes wide but its second column starts 1 TB further on
    std::vector<std::vector<std::string>> cases = {{"1D", "0D"}, {"137438953472D", "1D", "2305842871774740480D"}};
    for (auto& formats : cases) {
        SCOPED_TRACE(formats[1]);
        auto path = TestRoot() / "data" / "generated" / "table_outside_row.fits";
        std::vector<char*> names(formats.size(), const_cast<char*>("Column"));
        std::vector<char*> forms;
        for (auto& format : formats) {
            forms.push_back(format.data());
        }

        fitsfile* fptr = nullptr;
        int status(0);
        fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
        fits_create_tbl(fptr, BINARY_TBL, 3, formats.size(), names.data(), forms.data(), nullptr, "TABLE", &status);
        fits_close_file(fptr, &status);
        ASSERT_EQ(status, 0);

        Table table(path);
        ASSERT_TRUE(table.IsValid());
        EXPECT_EQ(table[1]->data_type, CARTA::UnsupportedType);
    }
}

TEST_F(FitsTableTest, SecondRowWidthIsIgnored) {
    auto path = TestRoot() / "data" / "generated" / "table_second_naxis1.fits";
    const char* names[] = {"RA"};
    const char* formats[] = {"1D"};
    std::vector<double> ra = {150.1, 150.2, 150.3};

    fitsfile* fptr = nullptr;
    int status(0);
    fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
    fits_create_tbl(fptr, BINARY_TBL, ra.size(), 1, const_cast<char**>(names), const_cast<char**>(formats), nullptr, "TABLE", &status);
    fits_write_col(fptr, TDOUBLE, 1, 1, 1, ra.size(), ra.data(), &status);
    fits_write_record(fptr, "NAXIS1  =                    1", &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    Table table(path);
    ASSERT_TRUE(table.IsValid());
    auto ra_column = DataColumn<double>::TryCast(table["RA"]);
    ASSERT_NE(ra_column, nullptr);
    EXPECT_EQ(ra_column->entries, ra);
}

TEST_F(FitsTableTest, IncompleteFile) {
    auto path = TestRoot() / "data" / "generated" / "table_incomplete.fits";
    const char* names[] = {"RA"};
    const char* formats[] = {"1D"};
    std::vector<double> ra(100);
    std::iota(ra.begin(), ra.end(), 1.5);

    fitsfile* fptr = nullptr;
    int status(0);
    LONGLONG data_start(0);
    fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
    fits_create_tbl(fptr, BINARY_TBL, ra.size(), 1, const_cast<char**>(names), const_cast<char**>(formats), nullptr, "TABLE", &status);
    fits_write_col(fptr, TDOUBLE, 1, 1, 1, ra.size(), ra.data(), &status);
    fits_get_hduaddrll(fptr, nullptr, &data_start, nullptr, &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    // Only the padding after the last row is missing
    auto table_end = data_start + ra.size() * sizeof(double);
    ASSERT_GT(fs::file_size(path), table_end);
    fs::resize_file(path, table_end);
    Table complete_table(path);
    ASSERT_TRUE(complete_table.IsValid());
    EXPECT_EQ(DataColumn<double>::TryCast(complete_table["RA"])->entries, ra);

    fs::resize_file(path, table_end - 1);
    Table cut_off_table(path);
    EXPECT_FALSE(cut_off_table.IsValid());
    EXPECT_FALSE(cut_off_table.ParseError().empty());

    // A client may still ask for rows of the refused catalog, because it isn't told about the failure when a session resumes
    TableController controller;
    CARTA::OpenCatalogFile open_request;
    open_request.set_directory(path.parent_path().string());
    open_request.set_name(path.filename().string());
    open_request.set_file_id(1);
    CARTA::OpenCatalogFileAck open_response;
    controller.OnOpenFileRequest(open_request, open_response);
    EXPECT_FALSE(open_response.success());
    EXPECT_EQ(open_response.message(), cut_off_table.ParseError());
    CARTA::CatalogFilterRequest filter_request;
    filter_request.set_file_id(1);
    EXPECT_NO_THROW(controller.OnFilterRequest(filter_request, [](const CARTA::CatalogFilterResponse&) {}));
}

TEST_F(FitsTableTest, TextEndsAtFirstNul) {
    auto path = TestRoot() / "data" / "generated" / "table_text_nul.fits";
    const char* names[] = {"Name"};
    const char* formats[] = {"7A"};
    // Padded with NULs, with leftover text after the NUL, as long as the column, with spaces before the NUL, and without text
    std::string rows("M31\0\0\0\0M33\0oldNGC 224M 1  \0x \0old  ", 35);

    fitsfile* fptr = nullptr;
    int status(0);
    fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
    fits_create_tbl(fptr, BINARY_TBL, 5, 1, const_cast<char**>(names), const_cast<char**>(formats), nullptr, "TABLE", &status);
    fits_write_tblbytes(fptr, 1, 1, rows.size(), reinterpret_cast<unsigned char*>(rows.data()), &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    Table table(path);
    ASSERT_TRUE(table.IsValid());
    auto column = DataColumn<std::string>::TryCast(table["Name"]);
    ASSERT_NE(column, nullptr);
    EXPECT_EQ(column->entries, (std::vector<std::string>{"M31", "M33", "NGC 224", "M 1", ""}));
}

TEST_F(FitsTableTest, AsciiTableIsRefused) {
    auto path = TestRoot() / "data" / "generated" / "table_ascii.fits";
    const char* names[] = {"ID"};
    const char* formats[] = {"I6"};
    std::vector<int> ids = {1, 2, 3};

    fitsfile* fptr = nullptr;
    int status(0);
    fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
    fits_create_tbl(fptr, ASCII_TBL, ids.size(), 1, const_cast<char**>(names), const_cast<char**>(formats), nullptr, "TABLE", &status);
    fits_write_col(fptr, TINT, 1, 1, 1, ids.size(), ids.data(), &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    for (bool header_only : {true, false}) {
        SCOPED_TRACE(header_only);
        Table table(path, header_only);
        EXPECT_FALSE(table.IsValid());
        EXPECT_NE(table.ParseError().find("ASCII"), std::string::npos);
    }
}

TEST_F(FitsTableTest, ScaledColumnsShowPhysicalValues) {
    struct ScaledColumn {
        const char* name;
        const char* format;
        double scale;
        double zero;
    };
    // The last column is wider in memory than in the file, and must not count as outside the row
    std::vector<ScaledColumn> columns = {{"int8", "1B", 1, -128}, {"uint16", "1I", 1, 32768}, {"uint32", "1J", 1, 2147483648.0},
        {"uint64", "1K", 1, 9223372036854775808.0}, {"shifted", "1K", 1, 100}, {"byte", "1B", 2, 0}, {"int", "1J", 0.5, 5},
        {"float", "1E", 2, 1}, {"double", "1D", 2, 1}, {"logical", "1L", 2, 1}, {"null", "1J", 0.5, 5}, {"unscaled", "1J", 1, 0},
        {"uint16_null", "1I", 1, 32768}, {"short", "1I", 0.5, 5}};
    std::vector<int> stored = {0, 1, 3};

    auto path = TestRoot() / "data" / "generated" / "table_scaled.fits";
    std::vector<char*> names;
    std::vector<char*> formats;
    for (auto& column : columns) {
        names.push_back(const_cast<char*>(column.name));
        formats.push_back(const_cast<char*>(column.format));
    }
    fitsfile* fptr = nullptr;
    int status(0);
    fits_create_file(&fptr, ("!" + path.string()).c_str(), &status);
    fits_create_tbl(fptr, BINARY_TBL, stored.size(), columns.size(), names.data(), formats.data(), nullptr, "TABLE", &status);
    for (int i = 0; i < columns.size(); i++) {
        if (columns[i].name == std::string("logical")) {
            char logical[] = {0, 1, 1};
            fits_write_col(fptr, TLOGICAL, i + 1, 1, 1, stored.size(), logical, &status);
        } else {
            fits_write_col(fptr, TINT, i + 1, 1, 1, stored.size(), stored.data(), &status);
        }
    }
    // Set the scales last, so that the integers above are stored as they are
    for (int i = 0; i < columns.size(); i++) {
        fits_write_key_fixdbl(fptr, fmt::format("TSCAL{}", i + 1).c_str(), columns[i].scale, 1, nullptr, &status);
        fits_write_key_fixdbl(fptr, fmt::format("TZERO{}", i + 1).c_str(), columns[i].zero, 0, nullptr, &status);
    }
    int null_value(3);
    fits_write_key(fptr, TINT, "TNULL11", &null_value, nullptr, &status);
    fits_write_key(fptr, TINT, "TNULL13", &null_value, nullptr, &status);
    fits_close_file(fptr, &status);
    ASSERT_EQ(status, 0);

    Table table(path);
    ASSERT_TRUE(table.IsValid());
    auto expect_values = [&](const std::string& name, auto expected) {
        SCOPED_TRACE(name);
        auto column = DataColumn<typename decltype(expected)::value_type>::TryCast(table[name]);
        ASSERT_NE(column, nullptr);
        EXPECT_EQ(column->entries, expected);
    };
    expect_values("int8", std::vector<int8_t>{-128, -127, -125});
    expect_values("uint16", std::vector<uint16_t>{32768, 32769, 32771});
    expect_values("uint32", std::vector<uint32_t>{2147483648, 2147483649, 2147483651});
    expect_values("uint64", std::vector<uint64_t>{9223372036854775808ULL, 9223372036854775809ULL, 9223372036854775811ULL});
    expect_values("shifted", std::vector<double>{100, 101, 103});
    expect_values("byte", std::vector<double>{0, 2, 6});
    expect_values("int", std::vector<double>{5, 5.5, 6.5});
    expect_values("float", std::vector<double>{1, 3, 7});
    expect_values("double", std::vector<double>{1, 3, 7});
    expect_values("logical", std::vector<uint8_t>{0, 1, 1});
    expect_values("unscaled", std::vector<int32_t>{0, 1, 3});
    expect_values("short", std::vector<double>{5, 5.5, 6.5});

    for (auto [name, value] : {std::pair("null", 5.5), std::pair("uint16_null", 32769.0)}) {
        auto null_column = DataColumn<double>::TryCast(table[name]);
        ASSERT_NE(null_column, nullptr);
        EXPECT_EQ(null_column->entries[1], value);
        EXPECT_TRUE(std::isnan(null_column->entries[2]));
    }
}

template <class T>
std::vector<T> FilteredValues(
    const std::vector<T>& values, CARTA::ComparisonOperator comparison_operator, double value, double secondary_value = 0) {
    DataColumn<T> column("column");
    column.entries = values;
    IndexList rows;
    column.FilterIndices(rows, false, comparison_operator, value, secondary_value);

    // The same filter on all rows as a subset
    IndexList subset(values.size());
    std::iota(subset.begin(), subset.end(), 0);
    column.FilterIndices(subset, true, comparison_operator, value, secondary_value);
    EXPECT_EQ(subset, rows);
    return column.GetColumnData(true, rows, 0, -1);
}

TEST_F(FitsTableTest, IntegerFilterWithFraction) {
    using Values = std::vector<int32_t>;
    Values values = {-3, -2, 1, 2, 3, 4};
    EXPECT_EQ(FilteredValues(values, CARTA::Equal, 2.5), Values());
    EXPECT_EQ(FilteredValues(values, CARTA::NotEqual, 2.5), values);
    EXPECT_EQ(FilteredValues(values, CARTA::Lesser, 2.5), (Values{-3, -2, 1, 2}));
    EXPECT_EQ(FilteredValues(values, CARTA::LessorOrEqual, 2.5), (Values{-3, -2, 1, 2}));
    EXPECT_EQ(FilteredValues(values, CARTA::Greater, 2.5), (Values{3, 4}));
    EXPECT_EQ(FilteredValues(values, CARTA::GreaterOrEqual, 2.5), (Values{3, 4}));
    EXPECT_EQ(FilteredValues(values, CARTA::RangeClosed, -2.5, 2.5), (Values{-2, 1, 2}));
    EXPECT_EQ(FilteredValues(values, CARTA::RangeOpen, -2.5, 2.5), (Values{-2, 1, 2}));

    // Without a fraction, the limit itself counts
    EXPECT_EQ(FilteredValues(values, CARTA::Equal, 2), (Values{2}));
    EXPECT_EQ(FilteredValues(values, CARTA::RangeClosed, -2, 3), (Values{-2, 1, 2, 3}));
    EXPECT_EQ(FilteredValues(values, CARTA::RangeOpen, -2, 3), (Values{1, 2}));
}

template <class T>
void TestFilterOutsideRange() {
    std::vector<T> none;
    std::vector<T> all = {std::numeric_limits<T>::min(), 5, std::numeric_limits<T>::max()};
    // The first limit above the range, and one that is far outside it
    for (double above : {std::ldexp(1.0, std::numeric_limits<T>::digits), 1e30}) {
        SCOPED_TRACE(above);
        double below = -above - 1e4;
        EXPECT_EQ(FilteredValues(all, CARTA::Equal, above), none);
        EXPECT_EQ(FilteredValues(all, CARTA::NotEqual, above), all);
        EXPECT_EQ(FilteredValues(all, CARTA::Lesser, above), all);
        EXPECT_EQ(FilteredValues(all, CARTA::LessorOrEqual, above), all);
        EXPECT_EQ(FilteredValues(all, CARTA::Greater, above), none);
        EXPECT_EQ(FilteredValues(all, CARTA::GreaterOrEqual, above), none);
        EXPECT_EQ(FilteredValues(all, CARTA::Equal, below), none);
        EXPECT_EQ(FilteredValues(all, CARTA::NotEqual, below), all);
        EXPECT_EQ(FilteredValues(all, CARTA::Lesser, below), none);
        EXPECT_EQ(FilteredValues(all, CARTA::LessorOrEqual, below), none);
        EXPECT_EQ(FilteredValues(all, CARTA::Greater, below), all);
        EXPECT_EQ(FilteredValues(all, CARTA::GreaterOrEqual, below), all);
        EXPECT_EQ(FilteredValues(all, CARTA::RangeClosed, below, above), all);
        EXPECT_EQ(FilteredValues(all, CARTA::RangeOpen, below, above), all);
    }
}

TEST_F(FitsTableTest, IntegerFilterOutsideRange) {
    TestFilterOutsideRange<uint8_t>();
    TestFilterOutsideRange<int16_t>();
    TestFilterOutsideRange<uint64_t>();
}

TEST_F(FitsTableTest, FilterWithNanMatchesNothing) {
    // The frontend sends NaN for text that it can't parse, such as "> 1,000"
    double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<int32_t> integers = {-3, 0, 5};
    std::vector<float> floats = {-3, 0, 5};
    for (auto comparison_operator :
        {CARTA::Equal, CARTA::Lesser, CARTA::LessorOrEqual, CARTA::Greater, CARTA::GreaterOrEqual, CARTA::RangeClosed, CARTA::RangeOpen}) {
        SCOPED_TRACE(comparison_operator);
        EXPECT_TRUE(FilteredValues(integers, comparison_operator, nan, 10).empty());
        EXPECT_TRUE(FilteredValues(floats, comparison_operator, nan, 10).empty());
    }
    EXPECT_EQ(FilteredValues(integers, CARTA::NotEqual, nan), integers);
    EXPECT_EQ(FilteredValues(floats, CARTA::NotEqual, nan), floats);
}

TEST_F(FitsTableTest, IntegerFilterKeepsLargeIds) {
    // These differ by one, but are the same number as double
    std::vector<int64_t> ids = {9007199254740992, 9007199254740993};
    EXPECT_EQ(FilteredValues(ids, CARTA::Greater, 9007199254740992.0), (std::vector<int64_t>{9007199254740993}));
    EXPECT_EQ(FilteredValues(ids, CARTA::Equal, 9007199254740992.0), (std::vector<int64_t>{9007199254740992}));
}

TEST_F(FitsTableTest, FloatFilterMatchesTypedNumber) {
    std::vector<float> values = {0.1f, 0.2f, std::numeric_limits<float>::quiet_NaN()};
    EXPECT_EQ(FilteredValues(values, CARTA::Equal, 0.1), (std::vector<float>{0.1f}));
    EXPECT_EQ(FilteredValues(values, CARTA::NotEqual, 0.1).size(), 2);
    EXPECT_EQ(FilteredValues(values, CARTA::LessorOrEqual, 0.2), (std::vector<float>{0.1f, 0.2f}));
}
