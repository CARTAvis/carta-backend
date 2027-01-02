/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Column.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>

#include <fitsio.h>
#include <spdlog/fmt/fmt.h>

namespace carta {

Column::Column(const std::string& name_chr) {
    name = name_chr;
    data_type = CARTA::UnsupportedType;
    data_type_size = 0;
    data_offset = 0;
}

// Integer column of a VOTable. Integers have no value for an empty cell, so it remembers which cells are empty
template <class T>
class VoIntegerColumn : public DataColumn<T> {
public:
    VoIntegerColumn(const std::string& name_chr, const pugi::xml_node& field) : DataColumn<T>(name_chr) {
        // The field can name a number that stands for an empty cell
        auto values =
            field.find_child([](const pugi::xml_node& node) { return node.name() == std::string("VALUES") && node.attribute("null"); });
        auto null_attribute = values.attribute("null");
        if (strpbrk(null_attribute.as_string(), "0123456789")) {
            _null_value = null_attribute.as_int();
        }
    }
    void Resize(size_t capacity) override {
        DataColumn<T>::Resize(capacity);
        _is_empty.resize(capacity);
    }
    void SetFromText(const pugi::xml_text& text, size_t index) override {
        DataColumn<T>::SetFromText(text, index);
        // An empty cell is read as 0, so the text of other cells doesn't have to be checked
        bool is_blank = this->entries[index] == 0 && std::string(text.as_string()).find_first_not_of(" \t\r\n") == std::string::npos;
        if (is_blank || (_null_value && text.as_int() == *_null_value)) {
            SetEmpty(index);
        }
    }
    void SetEmpty(size_t index) override {
        DataColumn<T>::SetEmpty(index);
        _is_empty[index] = 1;
    }
    std::unique_ptr<Column> WithEmptyCells() override {
        if (std::find(_is_empty.begin(), _is_empty.end(), 1) == _is_empty.end()) {
            std::vector<uint8_t>().swap(_is_empty);
            return nullptr;
        }
        auto column = std::make_unique<DataColumn<double>>(this->name);
        column->id = this->id;
        column->unit = this->unit;
        column->ucd = this->ucd;
        column->description = this->description;
        column->Resize(this->entries.size());
        for (size_t i = 0; i < this->entries.size(); i++) {
            column->entries[i] = _is_empty[i] ? std::numeric_limits<double>::quiet_NaN() : this->entries[i];
        }
        return column;
    }

private:
    std::optional<int> _null_value;
    // Not std::vector<bool>, because the rows are filled in parallel
    std::vector<uint8_t> _is_empty;
};

std::unique_ptr<Column> Column::FromField(const pugi::xml_node& field) {
    auto data_type = field.attribute("datatype");
    std::string name = field.attribute("name").as_string();
    std::string array_size_string = field.attribute("arraysize").as_string();
    std::string type_string = data_type.as_string();

    std::unique_ptr<Column> column;

    if (type_string == "char" || type_string == "unicodeChar") {
        column = std::make_unique<DataColumn<std::string>>(name);
    } else if (!array_size_string.empty()) {
        // Can't support array-based column types other than char
        column = std::make_unique<Column>(name);
    } else if (type_string == "int") {
        column = std::make_unique<VoIntegerColumn<int32_t>>(name, field);
    } else if (type_string == "short") {
        column = std::make_unique<VoIntegerColumn<int16_t>>(name, field);
    } else if (type_string == "unsignedByte") {
        column = std::make_unique<VoIntegerColumn<uint8_t>>(name, field);
    } else if (type_string == "long") {
        // Empty cells stay 0, because the digits of large ids would be lost in a column of doubles
        column = std::make_unique<DataColumn<int64_t>>(name);
    } else if (type_string == "float") {
        column = std::make_unique<DataColumn<float>>(name);
    } else if (type_string == "double") {
        column = std::make_unique<DataColumn<double>>(name);
    } else if (type_string == "boolean") {
        column = std::make_unique<DataColumn<uint8_t>>(name, true);
    } else {
        column = std::make_unique<Column>(name);
    }

    column->id = field.attribute("ID").as_string();
    auto description_node = field.child("DESCRIPTION");
    if (description_node) {
        column->description = description_node.child_value();
    } else {
        column->description = field.attribute("description").as_string();
    }
    column->unit = field.attribute("unit").as_string();
    column->ucd = field.attribute("ucd").as_string();
    return column;
}

std::unique_ptr<Column> Column::FromValues(const std::vector<std::string>& values, std::string name) {
    auto data_column_ptr = std::make_unique<DataColumn<std::string>>(name);
    data_column_ptr->Resize(values.size());
    if (data_column_ptr != nullptr) {
        for (auto row_index = 0; row_index < values.size(); row_index++) {
            data_column_ptr->SetFromValue(values[row_index], row_index);
        }
    }

    data_column_ptr->id = "";
    data_column_ptr->description = "";
    data_column_ptr->unit = "";
    data_column_ptr->ucd = "";
    return data_column_ptr;
}

void TrimSpaces(std::string& str) {
    str.erase(str.find_last_not_of(' ') + 1);
}

// Create a column based on the FITS column data type
std::unique_ptr<Column> ColumnFromFitsType(int type, const std::string& col_name) {
    switch (type) {
        case TBYTE:
            return std::make_unique<DataColumn<uint8_t>>(col_name);
        case TSBYTE:
            return std::make_unique<DataColumn<int8_t>>(col_name);
        case TUSHORT:
            return std::make_unique<DataColumn<uint16_t>>(col_name);
        case TSHORT:
            return std::make_unique<DataColumn<int16_t>>(col_name);
            // TODO: What are the appropriate widths for TINT and TUINT?
        case TULONG:
            return std::make_unique<DataColumn<uint32_t>>(col_name);
        case TLONG:
            return std::make_unique<DataColumn<int32_t>>(col_name);
        case TFLOAT:
            return std::make_unique<DataColumn<float>>(col_name);
#ifdef TULONGLONG
        case TULONGLONG:
            return std::make_unique<DataColumn<uint64_t>>(col_name);
#endif
        case TLONGLONG:
            return std::make_unique<DataColumn<int64_t>>(col_name);
        case TDOUBLE:
            return std::make_unique<DataColumn<double>>(col_name);
        case TLOGICAL:
            return std::make_unique<DataColumn<u_int8_t>>(col_name, true);
            // TODO: Consider supporting complex numbers through std::complex
        case TCOMPLEX:
        case TDBLCOMPLEX:
        default:
            return std::make_unique<Column>(col_name);
    }
}

// FITS stores unsigned integers and signed bytes as the type of the same size with the other sign, shifted by half the range
template <class T>
class ShiftedColumn : public DataColumn<T> {
public:
    using DataColumn<T>::DataColumn;
    void FillFromBuffer(const uint8_t* ptr, int num_rows, size_t stride) override {
        DataColumn<T>::FillFromBuffer(ptr, num_rows, stride);
        for (auto& value : this->entries) {
            // Shifting by half the range is the same as flipping the top bit
            value = static_cast<T>(value ^ (1ULL << (8 * sizeof(T) - 1)));
        }
    }
};

// Column of numbers that are stored as type T, and stand for (number * scale + zero). One integer can mark missing values
template <class T>
class ScaledColumn : public DataColumn<double> {
public:
    ScaledColumn(const std::string& name_chr, double scale, double zero, std::optional<int64_t> null_value)
        : DataColumn<double>(name_chr), _scale(scale), _zero(zero), _null_value(null_value) {}
    void FillFromBuffer(const uint8_t* ptr, int num_rows, size_t stride) override {
        DataColumn<T> stored(name);
        stored.data_offset = data_offset;
        stored.Resize(entries.size());
        stored.FillFromBuffer(ptr, num_rows, stride);
        std::transform(stored.entries.begin(), stored.entries.end(), entries.begin(), [&](T value) {
            bool is_null = std::is_integral_v<T> && _null_value && value == *_null_value;
            return is_null ? std::numeric_limits<double>::quiet_NaN() : value * _scale + _zero;
        });
    }

private:
    double _scale;
    double _zero;
    std::optional<int64_t> _null_value;
};

// Create a column for a FITS column with TSCAL or TZERO keywords, and maybe TNULL
std::unique_ptr<Column> ScaledColumnFromFitsType(
    int type, const std::string& col_name, double scale, double zero, std::optional<int64_t> null_value) {
    // Unsigned columns that mark missing values become doubles too, except 64-bit ones, which would lose digits
    bool can_shift = scale == 1.0 && (!null_value || type == TLONGLONG);
    switch (type) {
        case TBYTE:
            if (can_shift && zero == -128.0) {
                return std::make_unique<ShiftedColumn<int8_t>>(col_name);
            }
            return std::make_unique<ScaledColumn<uint8_t>>(col_name, scale, zero, null_value);
        case TSHORT:
            if (can_shift && zero == 32768.0) {
                return std::make_unique<ShiftedColumn<uint16_t>>(col_name);
            }
            return std::make_unique<ScaledColumn<int16_t>>(col_name, scale, zero, null_value);
        case TLONG:
            if (can_shift && zero == 2147483648.0) {
                return std::make_unique<ShiftedColumn<uint32_t>>(col_name);
            }
            return std::make_unique<ScaledColumn<int32_t>>(col_name, scale, zero, null_value);
        case TLONGLONG:
            if (can_shift && zero == 9223372036854775808.0) {
                return std::make_unique<ShiftedColumn<uint64_t>>(col_name);
            }
            return std::make_unique<ScaledColumn<int64_t>>(col_name, scale, zero, null_value);
        case TFLOAT:
            return std::make_unique<ScaledColumn<float>>(col_name, scale, zero, null_value);
        case TDOUBLE:
            return std::make_unique<ScaledColumn<double>>(col_name, scale, zero, null_value);
        default:
            // Other types can't be scaled
            return ColumnFromFitsType(type, col_name);
    }
}

std::unique_ptr<Column> Column::FromFitsPtr(fitsfile* fits_ptr, int column_index) {
    int status = 0;
    char col_name[80];
    char unit[80];
    int col_type;
    long col_repeat;
    long col_width;
    double scale(1.0);
    double zero(0.0);
    // get column name, unit, scaling, type and sizes
    fits_get_bcolparms(fits_ptr, column_index, col_name, unit, nullptr, nullptr, &scale, &zero, nullptr, nullptr, &status);
    fits_get_coltype(fits_ptr, column_index, &col_type, &col_repeat, &col_width, &status);

    std::unique_ptr<Column> column;

    if (col_type == TSTRING) {
        if (col_width == col_repeat) {
            // Only support single string columns (i.e. width is same size as repeat size)
            column = std::make_unique<DataColumn<std::string>>(col_name);
            column->data_type_size = col_repeat;
        } else {
            column = ColumnFromFitsType(col_type, col_name);
            std::make_unique<Column>(col_name);
        }
    } else if (col_repeat != 1) {
        // Can't support array-based column types, or columns without any value
        column = std::make_unique<Column>(col_name);
    } else if (scale != 1.0 || zero != 0.0) {
        LONGLONG null_number(0);
        int null_status(0);
        fits_read_key(fits_ptr, TLONGLONG, fmt::format("TNULL{}", column_index).c_str(), &null_number, nullptr, &null_status);
        column =
            ScaledColumnFromFitsType(col_type, col_name, scale, zero, null_status ? std::nullopt : std::optional<int64_t>(null_number));
    } else {
        column = ColumnFromFitsType(col_type, col_name);
    }

    // cfitsio has already worked out where each column starts in a row, whatever its type
    size_t data_offset = fits_ptr->Fptr->tableptr[column_index - 1].tbcol;
    size_t row_size = fits_ptr->Fptr->rowlength;
    // The width in the file, because the values of scaled columns are larger in memory
    size_t stored_size = col_width;
    if (data_offset > row_size || stored_size > row_size - data_offset) {
        // Huge repeat counts can overflow cfitsio's own check that the columns fit in a row
        column = std::make_unique<Column>(col_name);
    }
    column->data_offset = data_offset;
    column->unit = unit;
    TrimSpaces(column->unit);

    // Optional keywords for VOTable compatibility: description and UCD
    char keyword[80];
    fits_read_key(fits_ptr, TSTRING, fmt::format("TCOMM{}", column_index).c_str(), keyword, nullptr, &status);
    column->description = keyword;
    fits_read_key(fits_ptr, TSTRING, fmt::format("TUCD{}", column_index).c_str(), keyword, nullptr, &status);
    column->ucd = keyword;

    TrimSpaces(column->description);
    TrimSpaces(column->ucd);

    return column;
}

// Specialisation for string type, in order to trim whitespace at the end of the entry
template <>
void DataColumn<std::string>::FillFromBuffer(const uint8_t* ptr, int num_rows, size_t stride) {
    // Shifts by the column's offset
    ptr += data_offset;

    if (!stride || !data_type_size || num_rows > entries.size()) {
        return;
    }

    for (auto i = 0; i < num_rows; i++) {
        auto& s = entries[i];

        // Text ends at the first NUL, or fills the column. Trim whitespace at its end
        size_t string_size = strnlen(reinterpret_cast<const char*>(ptr), data_type_size);
        while (string_size > 0 && ptr[string_size - 1] == ' ') {
            string_size--;
        }
        // Fill string with the trimmed substring
        if (string_size > 0) {
            s.resize(string_size);
            memcpy(s.data(), ptr, string_size);
        }
        ptr += stride;
    }
}

// Specialisation for strings because they don't support std::isnan
template <>
void DataColumn<std::string>::SortIndices(IndexList& indices, bool ascending) const {
    if (indices.empty() || entries.empty()) {
        return;
    }

    // Perform ascending or descending sort
    if (ascending) {
        parallel_sort(indices.begin(), indices.end(), [&](int64_t a, int64_t b) { return entries[a] < entries[b]; });
    } else {
        parallel_sort(indices.begin(), indices.end(), [&](int64_t a, int64_t b) { return entries[a] > entries[b]; });
    }
}

// Specialisation for logical type, because we need to convert from T/F characters to bool.
// Logical type stored in uint8_t, to avoid std::vector<bool> complexities.
template <>
void DataColumn<uint8_t>::FillFromBuffer(const uint8_t* ptr, int num_rows, size_t stride) {
    // Shifts by the column's offset
    ptr += data_offset;

    if (!stride || !data_type_size || num_rows > entries.size()) {
        return;
    }

    if (_is_logical_field) {
        for (auto i = 0; i < num_rows; i++) {
            char val = *ptr;
            entries[i] = (val == 'T');
            ptr += stride;
        }
    } else {
        for (auto i = 0; i < num_rows; i++) {
            entries[i] = *ptr;
            ptr += stride;
        }
    }
}

// String is a special case, because we store the data as a repeated string field instead of binary data
template <>
void DataColumn<std::string>::FillColumnData(
    CARTA::ColumnData& column_data, bool fill_subset, const IndexList& indices, int64_t start, int64_t end) const {
    column_data.set_data_type(CARTA::String);
    auto values = GetColumnData(fill_subset, indices, start, end);
    *column_data.mutable_string_data() = {values.begin(), values.end()};
}

} // namespace carta
