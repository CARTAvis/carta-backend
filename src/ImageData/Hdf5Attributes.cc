/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # Hdf5Attributes.cc: get HDF5 header attributes in casacore::Record
#include "Hdf5Attributes.h"

#include <algorithm>
#include <limits>
#include <vector>

#include <spdlog/fmt/fmt.h>

#include <casacore/casa/HDF5/HDF5DataType.h>
#include <casacore/casa/HDF5/HDF5Error.h>

using namespace carta;

namespace {

// Pads a card with spaces to 80 bytes. fmt pads to 80 characters, which makes a card with UTF-8 characters longer.
std::string PadCard(std::string card) {
    if (card.size() < 80) {
        card.append(80 - card.size(), ' ');
    }
    return card;
}

} // namespace

void Hdf5Attributes::ReadAttributes(hid_t group_hid, casacore::Vector<casacore::String>& headers) {
    // Reads attributes into FITS-format "name = value" strings
    struct Card {
        std::string name;
        std::string value;
        bool order_valid;
        hsize_t order;
    };
    struct Cards {
        std::vector<Card> cards;
        std::string error;
    } cards;

    auto attr_info = [](hid_t loc_id, const char* name, const H5A_info_t* ainfo, void* opdata) -> herr_t {
        auto cards = reinterpret_cast<Cards*>(opdata);
        hid_t attr = H5Aopen(loc_id, name, H5P_DEFAULT);
        hid_t atype = (attr >= 0) ? H5Aget_type(attr) : -1;
        hid_t aspace = (attr >= 0) ? H5Aget_space(attr) : -1;
        herr_t status(0);

        // Do not throw through the HDF5 library
        auto set_error = [&](const char* message) noexcept {
            status = -1;
            try {
                cards->error = message;
            } catch (...) {
            }
        };
        try {
            if (attr < 0 || atype < 0 || aspace < 0) {
                throw casacore::HDF5Error(fmt::format("Cannot open attribute {}", name));
            } else if (H5Sget_simple_extent_type(aspace) == H5S_SCALAR) {
                // Skip arrays and empty (null) attributes, which have no single value
                std::string value = Hdf5Attributes::ReadScalar(attr, atype, name);
                cards->cards.push_back({name, value, static_cast<bool>(ainfo->corder_valid), ainfo->corder});
            }
        } catch (const casacore::AipsError& err) {
            set_error(err.getMesg().c_str());
        } catch (const std::exception& err) {
            set_error(err.what());
        } catch (...) {
            status = -1;
        }

        if (atype >= 0) {
            H5Tclose(atype);
        }
        if (aspace >= 0) {
            H5Sclose(aspace);
        }
        if (attr >= 0) {
            H5Aclose(attr);
        }
        return status;
    };

    // Iterate over the attributes by name, which works whether or not the creation order is tracked
    if (H5Aiterate2(group_hid, H5_INDEX_NAME, H5_ITER_INC, nullptr, attr_info, &cards) < 0) {
        if (cards.error.empty()) {
            throw casacore::HDF5Error("Cannot read the attributes of the image header");
        }
        // The message of an HDF5Error already says that it is an HDF5 error
        throw casacore::AipsError(cards.error);
    }

    auto& card_list = cards.cards;
    bool order_valid = std::all_of(card_list.begin(), card_list.end(), [](const Card& card) { return card.order_valid; });
    if (order_valid) {
        // The order in which they were written
        std::sort(card_list.begin(), card_list.end(), [](const Card& a, const Card& b) { return a.order < b.order; });
    } else {
        // An HDF5 1.8 or later file keeps the creation order of more than 8 attributes only when it is tracked (#1732).
        // Then put the cards which FITS requires first in their FITS order, then the axis types, which some readers need
        // before the other axis keywords, and the others by name.
        auto axis_number = [](const std::string& name, const std::string& prefix) -> int {
            // 1 to 999 for prefix1 to prefix999, otherwise 0
            if (name.rfind(prefix, 0) != 0) {
                return 0;
            }
            std::string digits = name.substr(prefix.size());
            if (digits.empty() || digits.size() > 3 || digits[0] == '0' ||
                !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                return 0;
            }
            return std::stoi(digits);
        };
        auto fits_position = [&](const std::string& name) -> int {
            if (name == "SIMPLE") {
                return 0;
            } else if (name == "BITPIX") {
                return 1;
            } else if (name == "NAXIS") {
                return 2;
            } else if (int axis = axis_number(name, "NAXIS")) {
                return 2 + axis;
            } else if (int axis = axis_number(name, "CTYPE")) {
                return 1002 + axis;
            }
            return std::numeric_limits<int>::max();
        };
        std::stable_sort(card_list.begin(), card_list.end(),
            [&](const Card& a, const Card& b) { return fits_position(a.name) < fits_position(b.name); });
    }

    headers.resize(card_list.size() + 1);
    for (size_t i = 0; i < card_list.size(); ++i) {
        headers(i) = card_list[i].value;
    }
    headers(card_list.size()) = "END";
}

std::string Hdf5Attributes::ReadScalar(hid_t attr_id, hid_t data_type_id, const std::string& name) {
    // Handle a scalar field.
    int sz = H5Tget_size(data_type_id);
    switch (H5Tget_class(data_type_id)) {
        case H5T_INTEGER: {
            // The definition of the native boolean type has changed in the HDF5 library.
            // We check for both options to support files generated by converters built with an older version of HDF5.
            if (((sz == 1) && (H5Tget_sign(data_type_id) == H5T_SGN_NONE)) || ((sz == 4) && (H5Tget_sign(data_type_id) == H5T_SGN_2))) {
                casacore::Bool value;
                casacore::HDF5DataType data_type((casacore::Bool*)0);
                if (H5Aread(attr_id, data_type.getHidMem(), &value) < 0) {
                    throw casacore::HDF5Error("Cannot read attribute " + name);
                }
                std::string value_string = (value ? "T" : "F");
                std::string key_value = fmt::format("{:<8}= {}", name, value_string);
                return PadCard(key_value);
            } else {
                casacore::Int64 value;
                casacore::HDF5DataType data_type((casacore::Int64*)0);
                if (H5Aread(attr_id, data_type.getHidMem(), &value) < 0) {
                    throw casacore::HDF5Error("Cannot read attribute " + name);
                }
                std::string key_value = fmt::format("{:<8}= {}", name, std::to_string(value));
                return PadCard(key_value);
            }
        } break;
        case H5T_FLOAT: {
            casacore::Double value;
            casacore::HDF5DataType data_type((casacore::Double*)0);
            if (H5Aread(attr_id, data_type.getHidMem(), &value) < 0) {
                throw casacore::HDF5Error("Cannot read attribute " + name);
            }
            std::string key_value = fmt::format("{:<8}= {:#.13G}", name, value);
            return PadCard(key_value);
        } break;
        case H5T_STRING: {
            // Read in the character set of the file. A fixed-size memory type of another character set fails to convert.
            bool variable_size = H5Tis_variable_str(data_type_id) > 0;
            std::vector<char> fixed_buffer(variable_size ? 0 : sz + 1, '\0');
            char* variable_buffer(nullptr);
            herr_t status(-1);
            hid_t mem_type = H5Tcopy(H5T_C_S1);
            if (mem_type >= 0 && H5Tset_cset(mem_type, H5Tget_cset(data_type_id)) >= 0 &&
                H5Tset_size(mem_type, variable_size ? H5T_VARIABLE : sz + 1) >= 0) {
                status = H5Aread(attr_id, mem_type, variable_size ? static_cast<void*>(&variable_buffer) : fixed_buffer.data());
            }
            if (mem_type >= 0) {
                H5Tclose(mem_type);
            }
            if (status < 0) {
                throw casacore::HDF5Error("Cannot read attribute " + name);
            }
            std::string value_string;
            if (!variable_size) {
                value_string = fixed_buffer.data();
            } else if (variable_buffer != nullptr) {
                try {
                    value_string = variable_buffer;
                } catch (...) {
                    H5free_memory(variable_buffer);
                    throw;
                }
                H5free_memory(variable_buffer);
            }
            std::string key_value = fmt::format("{:<8}= '{}'", name, value_string);
            return PadCard(key_value);
        } break;
        default:
            throw casacore::HDF5Error("Unknown data type of scalar attribute " + name);
    }
}
