/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Table.h"

#include <fstream>
#include <iostream>

#include <fitsio.h>

#include "Logger/Logger.h"
#include "ThreadManager/ThreadManager.h"
#include "Util/File.h"
#include "Util/FileSystem.h"

namespace carta {

Table::Table(const std::string& filename, bool header_only) : _valid(false), _filename(filename), _num_rows(0), _available_rows(0) {
    fs::path file_path(filename);
    std::error_code error_code;
    if (!fs::exists(file_path, error_code)) {
        _parse_error_message = "File does not exist or cannot be read!";
        return;
    }

    auto magic_number = GetMagicNumber(filename);
    if (magic_number == FITS_MAGIC_NUMBER) {
        _valid = ConstructFromFITS(header_only);
        _file_type = CARTA::FITSTable;
    } else if (magic_number == XML_MAGIC_NUMBER) {
        _valid = ConstructFromXML(header_only);
        _file_type = CARTA::VOTable;
    } else {
    }
}

// Finds the <DATA> tag, but not in comments and CDATA sections. If there is none yet, position is set to where the search has to go on
// once more text has been added.
static size_t FindDataTag(const std::string& text, size_t& position) {
    const std::string comment("<!--"), cdata("<![CDATA["), data_tag("<DATA");
    while ((position = text.find('<', position)) != std::string::npos) {
        if (text.size() - position < cdata.size()) {
            return std::string::npos;
        }
        size_t next(position + 1);
        if (text.compare(position, comment.size(), comment) == 0) {
            next = text.find("-->", position + comment.size());
        } else if (text.compare(position, cdata.size(), cdata) == 0) {
            next = text.find("]]>", position + cdata.size());
        } else if (text.compare(position, data_tag.size(), data_tag) == 0 &&
                   std::string("> /\t\r\n").find(text[position + data_tag.size()]) != std::string::npos) {
            return position;
        }
        if (next == std::string::npos) {
            return std::string::npos;
        }
        position = next;
    }
    position = text.size();
    return std::string::npos;
}

std::string Table::GetHeader(const std::string& filename) {
    std::ifstream in(filename);
    std::string header_string;

    std::string block(HEADER_BLOCK_SIZE, 0);
    size_t position(0);

    while (header_string.size() < MAX_HEADER_SIZE) {
        in.read(block.data(), block.size());
        if (in.gcount() == 0) {
            break;
        }
        header_string.append(block, 0, in.gcount());

        // Resize to exclude the start of the <DATA> tag
        auto data_index = FindDataTag(header_string, position);
        if (data_index != std::string::npos) {
            header_string.resize(data_index);
            break;
        }
    }
    return header_string;
}

bool Table::ConstructFromXML(bool header_only) {
    pugi::xml_document doc;

    // read only as far as the data and construct a header from this
    if (header_only) {
        std::string header_string = GetHeader(_filename);
        if (header_string.size() >= MAX_HEADER_SIZE) {
            _parse_error_message = fmt::format("No XML element DATA in the first {} MB!", MAX_HEADER_SIZE / (1024 * 1024));
            return false;
        }
        auto result = doc.load_string(header_string.c_str(), pugi::parse_default | pugi::parse_fragment);
        if (!result && result.status != pugi::status_end_element_mismatch) {
            spdlog::error(result.description());
            _parse_error_message = fmt::format("Cannot parse XML: {}", result.description());
            return false;
        }
    } else {
        auto result = doc.load_file(_filename.c_str(), pugi::parse_default | pugi::parse_embed_pcdata);
        if (!result) {
            spdlog::error(result.description());
            _parse_error_message = fmt::format("Cannot parse XML: {}", result.description());
            return false;
        }
    }
    auto votable = doc.child("VOTABLE");

    if (!votable) {
        _parse_error_message = "Missing XML element VOTABLE!";
        return false;
    }

    PopulateCoosys(votable);

    auto resource = votable.child("RESOURCE");
    if (!resource) {
        _parse_error_message = "Missing XML element RESOURCE!";
        return false;
    }

    auto table_node = resource.child("TABLE");
    if (!table_node) {
        _parse_error_message = "Missing XML element TABLE!";
        return false;
    }

    auto description = table_node.child("DESCRIPTION");
    if (description) {
        _description = description.text().as_string();
    }

    PopulateParams(table_node);

    if (!PopulateFields(table_node)) {
        _parse_error_message = "Cannot parse table headers!";
        return false;
    }

    // Once fields are populated, stop parsing
    if (header_only) {
        auto num_rows_attribute = table_node.attribute("nrows");
        if (num_rows_attribute) {
            _available_rows = num_rows_attribute.as_int();
        }
        return true;
    }

    if (!PopulateRows(table_node)) {
        _parse_error_message = "Cannot parse table data!";
        return false;
    }

    return true;
}

bool Table::PopulateCoosys(const pugi::xml_node& votable) {
    if (!votable) {
        return false;
    }

    auto resource = votable.child("RESOURCE");
    if (!resource) {
        return false;
    }

    pugi::xml_node coosys_node;
    if (votable.child("COOSYS")) {
        coosys_node = votable.child("COOSYS");
    } else if (votable.child("DEFINITIONS").child("COOSYS")) {
        coosys_node = votable.child("DEFINITIONS").child("COOSYS");
    } else {
        coosys_node = resource.child("COOSYS");
    }

    if (coosys_node) {
        auto epoch = coosys_node.attribute("epoch").value();
        auto equinox = coosys_node.attribute("equinox").value();
        auto system = coosys_node.attribute("system").value();
        if (epoch) {
            _coosys.set_epoch(epoch);
        }
        if (equinox) {
            _coosys.set_equinox(equinox);
        }
        if (system) {
            _coosys.set_system(system);
        }
        return true;
    } else {
        return false;
    }
}

bool Table::PopulateParams(const pugi::xml_node& table) {
    if (!table) {
        return false;
    }

    for (auto& field : table.children("PARAM")) {
        std::string name = field.attribute("name").as_string();
        std::string value = field.attribute("value").as_string();
        auto description_node = field.child("DESCRIPTION");
        std::string description;
        if (description_node) {
            description = description_node.child_value();
        }
        _params.emplace_back(TableParam({name, description, value}));
    }

    return true;
}

bool Table::PopulateFields(const pugi::xml_node& table) {
    if (!table) {
        return false;
    }

    for (auto& field : table.children("FIELD")) {
        auto& column = _columns.emplace_back(Column::FromField(field));
        if (!column->name.empty()) {
            _column_name_map[column->name] = column.get();
        }
        if (!column->id.empty()) {
            _column_id_map[column->id] = column.get();
        }
    }

    return !_columns.empty();
}

bool Table::PopulateRows(const pugi::xml_node& table) {
    auto data = table.child("DATA");
    auto table_data = data.child("TABLEDATA");
    if (!table_data) {
        return false;
    }

    // VOTable standard specifies TABLEDATA element contains only TR children, which contain only TD children
    auto row_nodes = table_data.children();

    std::vector<pugi::xml_node> rows;
    for (auto& row : row_nodes) {
        rows.push_back(row);
    }

    _num_rows = rows.size();
    for (auto& column : _columns) {
        column->Resize(_num_rows);
    }

    ThreadManager::ApplyThreadLimit();
#pragma omp parallel for schedule(static) default(none) shared(_num_rows, rows)
    for (auto i = 0; i < _num_rows; i++) {
        auto& row = rows[i];
        auto column_iterator = _columns.begin();
        auto column_nodes = row.children();
        for (auto& td : column_nodes) {
            if (column_iterator == _columns.end()) {
                break;
            }
            (*column_iterator)->SetFromText(td.text(), i);
            column_iterator++;
        }

        // Fill remaining / missing columns
        while (column_iterator != _columns.end()) {
            (*column_iterator)->SetEmpty(i);
            column_iterator++;
        }
    }

    for (auto& column : _columns) {
        if (auto new_column = column->WithEmptyCells()) {
            for (auto* column_map : {&_column_name_map, &_column_id_map}) {
                for (auto& [key, mapped_column] : *column_map) {
                    if (mapped_column == column.get()) {
                        mapped_column = new_column.get();
                    }
                }
            }
            column = std::move(new_column);
        }
    }

    return true;
}

bool Table::ConstructFromFITS(bool header_only) {
    fitsfile* file_ptr = nullptr;
    int status = 0;
    // Open the file as written, not as cfitsio's extended filename syntax, then move to the first table HDU
    int hdu_type(IMAGE_HDU);
    fits_open_diskfile(&file_ptr, _filename.c_str(), READONLY, &status);
    while (!status && hdu_type == IMAGE_HDU) {
        fits_movrel_hdu(file_ptr, 1, &hdu_type, &status);
    }
    if (status) {
        status = 0;
        fits_close_file(file_ptr, &status);
        _parse_error_message = "File does not contain a FITS table!";
        return false;
    }
    if (hdu_type == ASCII_TBL) {
        // Its values are text, but the columns are read as binary numbers
        _parse_error_message = "ASCII FITS tables are not supported, please use a binary FITS table or a VOTable!";
        fits_close_file(file_ptr, &status);
        return false;
    }

    char ext_name[80];
    // read table extension name
    if (fits_read_key(file_ptr, TSTRING, "EXTNAME", ext_name, nullptr, &status)) {
        _parse_error_message = "Table does not contain an extension name";
        ext_name[0] = '\0';
        status = 0;
    }

    // Read table dimensions
    long long rows = 0;
    int num_cols = 0;
    fits_get_num_rowsll(file_ptr, &rows, &status);
    fits_get_num_cols(file_ptr, &num_cols, &status);
    // The width that the column offsets are based on. A search for NAXIS1 could find a second card with another value
    long long total_width = file_ptr->Fptr->rowlength;
    // Number of rows to allocate and read from the table. When reading the header, this will always be zero
    _num_rows = header_only ? 0 : rows;
    // Number of rows in the table itself
    _available_rows = rows;

    if (num_cols <= 0) {
        _parse_error_message = "Table is empty!";
        fits_close_file(file_ptr, &status);
        return false;
    }

    std::size_t size_bytes = 0;
    if (total_width > std::numeric_limits<int>::max() || __builtin_mul_overflow(total_width, _num_rows, &size_bytes)) {
        _parse_error_message = "Table is too large!";
        fits_close_file(file_ptr, &status);
        return false;
    }

    for (auto i = 1; i <= num_cols; i++) {
        auto& column = _columns.emplace_back(Column::FromFitsPtr(file_ptr, i));
        // Resize column's entries vector to contain all rows
        column->Resize(_num_rows);
        // Add columns to map
        if (!column->name.empty()) {
            _column_name_map[column->name] = column.get();
        }
    }
    if (_num_rows) {
        // Read entire table into a memory buffer
        auto buffer = std::make_unique<uint8_t[]>(size_bytes);
        LONGLONG data_start(0);
        fits_get_hduaddrll(file_ptr, nullptr, &data_start, nullptr, &status);
        fits_read_tblbytes(file_ptr, 1, 1, size_bytes, buffer.get(), &status);
        bool has_all_rows = data_start + size_bytes <= file_ptr->Fptr->filesize;
        // File is no longer needed after table is read
        int close_status(0);
        fits_close_file(file_ptr, &close_status);

        if (status) {
            // cfitsio also fails if only the padding after the last row is missing, so read the rows directly
            std::ifstream file(_filename, std::ios::binary);
            if (!has_all_rows || !file.seekg(data_start) || !file.read(reinterpret_cast<char*>(buffer.get()), size_bytes)) {
                _parse_error_message = "Table is incomplete or cannot be read!";
                return false;
            }
        }

        // Dynamic schedule of OpenMP division, as some columns will be easier to parse than others
        ThreadManager::ApplyThreadLimit();
#pragma omp parallel for default(none) schedule(dynamic) shared(num_cols, buffer, _num_rows, total_width)
        for (auto i = 0; i < num_cols; i++) {
            _columns[i]->FillFromBuffer(buffer.get(), _num_rows, total_width);
        }
    } else {
        fits_close_file(file_ptr, &status);
    }
    return true;
}

bool Table::IsValid() const {
    return _valid;
}

const Column* Table::GetColumnByName(const std::string& name) const {
    auto it = _column_name_map.find(name);
    if (it != _column_name_map.end()) {
        return it->second;
    }
    return nullptr;
}

const Column* Table::GetColumnById(const std::string& id) const {
    auto it = _column_id_map.find(id);
    if (it != _column_id_map.end()) {
        return it->second;
    }
    return nullptr;
}

const Column* Table::operator[](size_t i) const {
    if (i < _columns.size()) {
        return _columns[i].get();
    }
    return nullptr;
}

const Column* Table::operator[](const std::string& name_or_id) const {
    // Search first by ID and then by name
    auto id_result = GetColumnById(name_or_id);
    if (id_result) {
        return id_result;
    }
    return GetColumnByName(name_or_id);
}

size_t Table::NumColumns() const {
    return _columns.size();
}

size_t Table::NumRows() const {
    return _num_rows;
}

std::size_t Table::AvailableRows() const {
    return _available_rows;
}

const std::string& Table::Description() const {
    return _description;
}

TableView Table::View() const {
    return TableView(*this);
}

CARTA::CatalogFileType Table::Type() const {
    return _file_type;
}

std::string Table::ParseError() const {
    return _parse_error_message;
}

const CARTA::Coosys& Table::Coosys() const {
    return _coosys;
}
const std::string Table::Parameters() const {
    std::string parameter_string;

    for (auto& p : _params) {
        parameter_string += fmt::format("{}: {}\n", p.name, p.value);
    }
    return parameter_string;
}

} // namespace carta
