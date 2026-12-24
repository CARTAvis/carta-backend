/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <fstream>

#include "CommonTestUtilities.h"
#include "Table/Table.h"

using namespace carta;

fs::path XmlTables() {
    return TestRoot() / "data" / "tables" / "xml";
}

class VoTableTest : public ::testing::Test {};

TEST_F(VoTableTest, FailOnEmptyFilename) {
    Table table("");
    EXPECT_FALSE(table.IsValid());
}

TEST_F(VoTableTest, FailOnEmptyFilenameHeaderOnly) {
    Table table_header_only("", true);
    EXPECT_FALSE(table_header_only.IsValid());
}

TEST_F(VoTableTest, FailOnMissingResource) {
    Table table(XmlTables() / "no_resource.xml");
    EXPECT_FALSE(table.IsValid());
}

TEST_F(VoTableTest, FailOnMissingTable) {
    Table table(XmlTables() / "no_table.xml");
    EXPECT_FALSE(table.IsValid());
}

TEST_F(VoTableTest, FailOnMissingData) {
    Table table(XmlTables() / "no_data.xml");
    EXPECT_FALSE(table.IsValid());
}

TEST_F(VoTableTest, ParseMissingDataHeaderOnly) {
    Table table(XmlTables() / "empty_data.xml", true);
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 0);
}

TEST_F(VoTableTest, ParseMissingData) {
    Table table(XmlTables() / "empty_data.xml");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 0);
}

TEST_F(VoTableTest, ParseIvoaExampleHeaderOnly) {
    Table table(XmlTables() / "ivoa_example.xml", true);
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 0);
}

TEST_F(VoTableTest, ParseIvoaExample) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 3);
}

TEST_F(VoTableTest, CorrectFieldCount) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumColumns(), 8);
}

TEST_F(VoTableTest, CorrectFieldNames) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table[0]->name, "RA");
    EXPECT_EQ(table[1]->name, "Dec");
    EXPECT_EQ(table[2]->name, "Name");
    EXPECT_EQ(table[3]->name, "RVel");
    EXPECT_EQ(table[4]->name, "e_RVel");
    EXPECT_EQ(table[5]->name, "R");
    EXPECT_EQ(table[6]->name, "BooleanField");
    EXPECT_EQ(table[7]->name, "SingleCharField");
}

TEST_F(VoTableTest, CorrectFieldUnits) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table[0]->unit, "deg");
    EXPECT_EQ(table[1]->unit, "deg");
    EXPECT_TRUE(table[2]->unit.empty());
    EXPECT_EQ(table[3]->unit, "km/s");
    EXPECT_EQ(table[4]->unit, "km/s");
    EXPECT_EQ(table[5]->unit, "Mpc");
    EXPECT_TRUE(table[6]->unit.empty());
    EXPECT_TRUE(table[7]->unit.empty());
}

TEST_F(VoTableTest, CorrectFieldTypes) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table[0]->data_type, CARTA::Float);
    EXPECT_EQ(table[1]->data_type, CARTA::Float);
    EXPECT_EQ(table[2]->data_type, CARTA::String);
    EXPECT_EQ(table[3]->data_type, CARTA::Int32);
    EXPECT_EQ(table[4]->data_type, CARTA::Int16);
    EXPECT_EQ(table[5]->data_type, CARTA::Float);
    EXPECT_EQ(table[6]->data_type, CARTA::Bool);
    EXPECT_EQ(table[7]->data_type, CARTA::String);
}

TEST_F(VoTableTest, CorrectFieldSizes) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table[0]->data_type_size, 4);
    EXPECT_EQ(table[1]->data_type_size, 4);
    EXPECT_EQ(table[2]->data_type_size, 1);
    EXPECT_EQ(table[3]->data_type_size, 4);
    EXPECT_EQ(table[4]->data_type_size, 2);
    EXPECT_EQ(table[5]->data_type_size, 4);
}

TEST_F(VoTableTest, CorrectNameLookups) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table["RA"]->name, "RA");
    EXPECT_EQ(table["Dec"]->name, "Dec");
    EXPECT_EQ(table["Name"]->name, "Name");
    EXPECT_EQ(table["RVel"]->name, "RVel");
    EXPECT_EQ(table["e_RVel"]->name, "e_RVel");
    EXPECT_EQ(table["R"]->name, "R");
    EXPECT_EQ(table["dummy"], nullptr);
    EXPECT_EQ(table[""], nullptr);
}

TEST_F(VoTableTest, CorrectIdLookups) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_EQ(table["col1"]->id, "col1");
    EXPECT_EQ(table["col2"]->id, "col2");
    EXPECT_EQ(table["col3"]->id, "col3");
    EXPECT_EQ(table["col4"]->id, "col4");
    EXPECT_EQ(table["col5"]->id, "col5");
    EXPECT_EQ(table["col6"]->id, "col6");
}

TEST_F(VoTableTest, CorrectColumnTypes) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_NE(DataColumn<float>::TryCast(table["col1"]), nullptr);
    EXPECT_EQ(DataColumn<double>::TryCast(table["col1"]), nullptr);

    EXPECT_NE(DataColumn<std::string>::TryCast(table["col3"]), nullptr);
    EXPECT_EQ(DataColumn<int>::TryCast(table["col3"]), nullptr);

    EXPECT_NE(DataColumn<int>::TryCast(table["col4"]), nullptr);
    EXPECT_EQ(DataColumn<std::string>::TryCast(table["col4"]), nullptr);

    EXPECT_NE(DataColumn<int16_t>::TryCast(table["col5"]), nullptr);
    EXPECT_EQ(DataColumn<int>::TryCast(table["col5"]), nullptr);
}

TEST_F(VoTableTest, CorrectDataValues) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto& col1_vals = DataColumn<float>::TryCast(table["col1"])->entries;
    EXPECT_EQ(col1_vals.size(), 3);
    EXPECT_FLOAT_EQ(col1_vals[0], 10.68f);
    EXPECT_FLOAT_EQ(col1_vals[1], 287.43f);

    auto& col2_vals = DataColumn<float>::TryCast(table["col2"])->entries;
    EXPECT_EQ(col2_vals.size(), 3);
    EXPECT_FLOAT_EQ(col2_vals[0], 41.27f);
    EXPECT_FLOAT_EQ(col2_vals[1], -63.85f);

    auto& col3_vals = DataColumn<std::string>::TryCast(table["col3"])->entries;
    EXPECT_EQ(col3_vals.size(), 3);
    EXPECT_EQ(col3_vals[0], "N 224");
    EXPECT_EQ(col3_vals[1], "N 6744");

    auto& col5_vals = DataColumn<int16_t>::TryCast(table["col5"])->entries;
    EXPECT_EQ(col5_vals.size(), 3);
    EXPECT_EQ(col5_vals[0], 5);
    EXPECT_EQ(col5_vals[1], 6);
}

TEST_F(VoTableTest, FailOnWrongFilterType) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_FALSE(table.View().StringFilter(table["dummy"], "N 224"));
    EXPECT_FALSE(table.View().StringFilter(table["col1"], "N 224"));

    EXPECT_FALSE(table.View().NumericFilter(table["dummy"], CARTA::RangeClosed, 0, 100));
    EXPECT_FALSE(table.View().NumericFilter(table["col3"], CARTA::RangeClosed, 0, 100));
}

TEST_F(VoTableTest, PassOnCorrectFilterType) {
    Table table(XmlTables() / "ivoa_example.xml");
    EXPECT_TRUE(table.View().StringFilter(table["col3"], "N 224"));
    EXPECT_TRUE(table.View().NumericFilter(table["col1"], CARTA::RangeClosed, 0, 100));
}

TEST_F(VoTableTest, CaseSensitiveStringFilter) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.StringFilter(table["col3"], "N 224");
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["col3"], "n 224");
    EXPECT_EQ(view.NumRows(), 0);
    view.StringFilter(table["col3"], "N 598");
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(VoTableTest, CaseInsensitiveStringFilter) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.StringFilter(table["col3"], "N 224", true);
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["col3"], "n 224", true);
    EXPECT_EQ(view.NumRows(), 1);
    view.StringFilter(table["col3"], "N 598", true);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(VoTableTest, FailFilterExtractMistypedValues) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    auto double_vals = view.Values<double>(table["col1"]);
    EXPECT_TRUE(double_vals.empty());
    auto string_vals = view.Values<std::string>(table["col1"]);
    EXPECT_TRUE(string_vals.empty());

    view.StringFilter(table["col3"], "N 6744");
    auto float_vals = view.Values<float>(table["col3"]);
    EXPECT_TRUE(float_vals.empty());
}

TEST_F(VoTableTest, FilterExtractValues) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::GreaterOrEqual, 10);
    auto string_vals = view.Values<std::string>(table["col3"]);
    EXPECT_EQ(string_vals.size(), 3);
    EXPECT_EQ(string_vals[0], "N 224");

    view.StringFilter(table["col3"], "N 6744");
    auto float_vals = view.Values<float>(table["col1"]);
    EXPECT_EQ(float_vals.size(), 1);
    EXPECT_FLOAT_EQ(float_vals[0], 287.43f);
}

TEST_F(VoTableTest, NumericFilterEqual) {
    Table table(XmlTables() / "ivoa_example.xml");
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::Equal, 287.43);
    EXPECT_EQ(view.NumRows(), 1);
    view.Reset();
    view.NumericFilter(table["e_RVel"], CARTA::Equal, 3);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(VoTableTest, NumericFilterNotEqual) {
    Table table(XmlTables() / "ivoa_example.xml");
    auto view = table.View();
    view.NumericFilter(table["RA"], CARTA::NotEqual, 287.43);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["e_RVel"], CARTA::NotEqual, 3);
    EXPECT_EQ(view.NumRows(), 2);
}

TEST_F(VoTableTest, NumericFilterGreater) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::GreaterOrEqual, 10);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["col1"], CARTA::GreaterOrEqual, 11);
    EXPECT_EQ(view.NumRows(), 2);
    view.NumericFilter(table["col1"], CARTA::GreaterOrEqual, 300);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(VoTableTest, NumericFilterLesser) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::LessorOrEqual, 300);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["col1"], CARTA::LessorOrEqual, 11);
    EXPECT_EQ(view.NumRows(), 1);
    view.NumericFilter(table["col1"], CARTA::LessorOrEqual, 10);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(VoTableTest, NumericFilterRange) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::RangeClosed, 10, 300);
    EXPECT_EQ(view.NumRows(), 3);
    view.NumericFilter(table["col1"], CARTA::RangeClosed, 11, 300);
    EXPECT_EQ(view.NumRows(), 2);
    view.NumericFilter(table["col1"], CARTA::RangeClosed, 11, 14);
    EXPECT_EQ(view.NumRows(), 0);
}

TEST_F(VoTableTest, BooleanFilterEqual) {
    Table table(XmlTables() / "ivoa_example.xml");
    auto view = table.View();
    view.NumericFilter(table["BooleanField"], CARTA::Equal, 1);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["BooleanField"], CARTA::Equal, 0);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(VoTableTest, BooleanFilterNotEqual) {
    Table table(XmlTables() / "ivoa_example.xml");
    auto view = table.View();
    view.NumericFilter(table["BooleanField"], CARTA::NotEqual, 0);
    EXPECT_EQ(view.NumRows(), 2);
    view.Reset();
    view.NumericFilter(table["BooleanField"], CARTA::NotEqual, 1);
    EXPECT_EQ(view.NumRows(), 1);
}

TEST_F(VoTableTest, FailSortMissingColummn) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    EXPECT_FALSE(view.SortByColumn(nullptr));
}

TEST_F(VoTableTest, SortNumericAscending) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["col1"]));
    auto vals = view.Values<float>(table["col1"]);
    EXPECT_FLOAT_EQ(vals[0], 10.68f);
    EXPECT_FLOAT_EQ(vals[1], 23.48f);
    EXPECT_FLOAT_EQ(vals[2], 287.43f);
}

TEST_F(VoTableTest, SortNumericDescending) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["col1"], false));
    auto vals = view.Values<float>(table["col1"]);
    EXPECT_FLOAT_EQ(vals[0], 287.43f);
    EXPECT_FLOAT_EQ(vals[1], 23.48f);
    EXPECT_FLOAT_EQ(vals[2], 10.68f);
}

TEST_F(VoTableTest, SortNumericSubset) {
    Table table(XmlTables() / "ivoa_example.xml");

    // Ascending sort
    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::RangeClosed, 11, 300);
    EXPECT_TRUE(view.SortByColumn(table["col1"]));
    auto vals = view.Values<float>(table["col1"]);
    EXPECT_FLOAT_EQ(vals[0], 23.48f);
    EXPECT_FLOAT_EQ(vals[1], 287.43f);
}

TEST_F(VoTableTest, SortStringAscending) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["col3"]));
    auto vals = view.Values<std::string>(table["col3"]);
    EXPECT_EQ(vals[0], "N 224");
    EXPECT_EQ(vals[1], "N 598");
    EXPECT_EQ(vals[2], "N 6744");
}

TEST_F(VoTableTest, SortStringDescending) {
    Table table(XmlTables() / "ivoa_example.xml");

    auto view = table.View();
    EXPECT_TRUE(view.SortByColumn(table["col3"], false));
    auto vals = view.Values<std::string>(table["col3"]);
    EXPECT_EQ(vals[0], "N 6744");
    EXPECT_EQ(vals[1], "N 598");
    EXPECT_EQ(vals[2], "N 224");
}

TEST_F(VoTableTest, SortStringSubset) {
    Table table(XmlTables() / "ivoa_example.xml");

    // Ascending sort
    auto view = table.View();
    view.NumericFilter(table["col1"], CARTA::RangeClosed, 11, 300);
    EXPECT_TRUE(view.SortByColumn(table["col3"]));
    auto vals = view.Values<std::string>(table["col3"]);
    EXPECT_EQ(vals[0], "N 598");
    EXPECT_EQ(vals[1], "N 6744");
}

TEST_F(VoTableTest, ParseArrayFile) {
    Table table(XmlTables() / "array_types.xml");
    EXPECT_TRUE(table.IsValid());
    EXPECT_EQ(table.NumRows(), 3);
}

TEST_F(VoTableTest, IgnoreArrayTypes) {
    Table table(XmlTables() / "array_types.xml");
    EXPECT_EQ(table["FixedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["BoundedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["UnboundedArray"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["FixedArray2D"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["BoundedArray2D"]->data_type, CARTA::UnsupportedType);
    EXPECT_EQ(table["UnboundedArray2D"]->data_type, CARTA::UnsupportedType);
}

TEST_F(VoTableTest, CorrectScalarData) {
    Table table(XmlTables() / "array_types.xml");
    auto& scalar1_vals = DataColumn<float>::TryCast(table["Scalar1"])->entries;
    auto& scalar2_vals = DataColumn<float>::TryCast(table["Scalar2"])->entries;
    EXPECT_FLOAT_EQ(scalar1_vals[0], 1.0f);
    EXPECT_FLOAT_EQ(scalar1_vals[1], 2.0f);
    EXPECT_FLOAT_EQ(scalar1_vals[2], 3.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[0], 2.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[1], 4.0f);
    EXPECT_FLOAT_EQ(scalar2_vals[2], 6.0f);
}

TEST_F(VoTableTest, EmptyIntegerCells) {
    auto path = TestRoot() / "data" / "generated" / "table_empty_cells.xml";
    std::string fields;
    for (std::string type : {"unsignedByte", "short", "int"}) {
        fields += fmt::format(
            R"(<FIELD name="{0}" ID="{0}_id" datatype="{0}" unit="m" ucd="meta.id"><DESCRIPTION>About {0}</DESCRIPTION></FIELD>)", type);
        fields += fmt::format(R"(<FIELD name="{0}_null" datatype="{0}"><VALUES null="99"/></FIELD>)", type);
        fields += fmt::format(R"(<FIELD name="{0}_full" datatype="{0}"><VALUES null=""/></FIELD>)", type);
    }
    fields += R"(<FIELD name="last" datatype="int"/>)";
    std::string rows;
    // A row with values, one with empty cells, one with a blank cell, and one that ends before the last column
    for (std::string cells : {"<TD>7</TD><TD>8</TD><TD>0</TD>", "<TD/><TD>99</TD><TD>5</TD>", "<TD> </TD><TD/><TD>6</TD>"}) {
        rows += "<TR>" + cells + cells + cells + (rows.empty() ? "<TD>4</TD>" : "") + "</TR>";
    }
    std::ofstream(path) << "<?xml version=\"1.0\"?><VOTABLE><RESOURCE><TABLE>" << fields << "<DATA><TABLEDATA>" << rows
                        << "</TABLEDATA></DATA></TABLE></RESOURCE></VOTABLE>";

    Table table(path);
    ASSERT_TRUE(table.IsValid());
    auto expect_empty_after = [&](const std::string& name, double first_value) {
        SCOPED_TRACE(name);
        auto column = DataColumn<double>::TryCast(table[name]);
        ASSERT_NE(column, nullptr);
        ASSERT_EQ(column->entries.size(), 3);
        EXPECT_EQ(column->entries[0], first_value);
        EXPECT_TRUE(std::isnan(column->entries[1]));
        EXPECT_TRUE(std::isnan(column->entries[2]));
    };
    for (std::string type : {"unsignedByte", "short", "int"}) {
        expect_empty_after(type, 7);
        expect_empty_after(type + "_null", 8);
        EXPECT_EQ(table.GetColumnById(type + "_id"), table.GetColumnByName(type));
        EXPECT_EQ(table[type]->unit, "m");
        EXPECT_EQ(table[type]->ucd, "meta.id");
        EXPECT_EQ(table[type]->description, "About " + type);
    }
    expect_empty_after("last", 4);

    // Columns without empty cells keep their type
    auto byte_column = DataColumn<uint8_t>::TryCast(table["unsignedByte_full"]);
    auto short_column = DataColumn<int16_t>::TryCast(table["short_full"]);
    auto int_column = DataColumn<int32_t>::TryCast(table["int_full"]);
    ASSERT_TRUE(byte_column && short_column && int_column);
    EXPECT_EQ(byte_column->entries, (std::vector<uint8_t>{0, 5, 6}));
    EXPECT_EQ(short_column->entries, (std::vector<int16_t>{0, 5, 6}));
    EXPECT_EQ(int_column->entries, (std::vector<int32_t>{0, 5, 6}));
}

TEST_F(VoTableTest, LongHeaderListsAllColumns) {
    auto path = TestRoot() / "data" / "generated" / "long_header.xml";
    std::string start("<?xml version=\"1.0\"?><VOTABLE><RESOURCE><TABLE><FIELD name=\"first\" datatype=\"int\"/><!-- <DATA> ");
    std::string end("--><!-- <DATA > --><DESCRIPTION><![CDATA[<DATA/>]]></DESCRIPTION><FIELD name=\"last\" datatype=\"int\"/>");

    // The header is read in blocks of 64 KB: the tag lies across the first two, starts the second, or is further on
    for (size_t data_position : {65536 - 3, 65536, 500000}) {
        for (std::string data_tag : {"<DATA>", "<DATA >", "<DATA\n>"}) {
            // The information has to come from the header alone, so the data can't be parsed
            std::ofstream(path) << start << std::string(data_position - start.size() - end.size(), 'x') << end << data_tag << "<<<<<<<<";
            Table table(path.string(), true);
            EXPECT_TRUE(table.IsValid()) << data_position << data_tag << table.ParseError();
            EXPECT_EQ(table.NumColumns(), 2) << data_position << data_tag;
        }
    }
}

TEST_F(VoTableTest, BrokenXmlHasMessage) {
    auto path = TestRoot() / "data" / "generated" / "broken.xml";
    std::ofstream(path)
        << "<?xml version=\"1.0\"?><VOTABLE><RESOURCE><TABLE><FIELD name=\"a\" datatype=int/><DATA></DATA></TABLE></RESOURCE></VOTABLE>";
    for (bool header_only : {true, false}) {
        Table table(path.string(), header_only);
        EXPECT_FALSE(table.IsValid());
        EXPECT_FALSE(table.ParseError().empty());
    }
}

TEST_F(VoTableTest, FailOnHeaderWithoutEnd) {
    auto path = TestRoot() / "data" / "generated" / "endless_header.xml";
    std::ofstream(path) << "<?xml version=\"1.0\"?><VOTABLE><RESOURCE><TABLE><FIELD name=\"a\" datatype=\"int\"/><!--"
                        << std::string(MAX_HEADER_SIZE, 'x') << "--></TABLE></RESOURCE></VOTABLE>";
    Table table(path.string(), true);
    EXPECT_FALSE(table.IsValid());
    EXPECT_FALSE(table.ParseError().empty());
}
