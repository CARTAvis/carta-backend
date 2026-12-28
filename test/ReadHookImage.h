/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_TEST_READHOOKIMAGE_H_
#define CARTA_TEST_READHOOKIMAGE_H_

#include <functional>
#include <memory>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>

// Image that calls a function when its pixels are read, to act during a calculation: change requirements, move a region or
// close the file. Copies made by casacore (sub-images clone the image) share the pixels and the function.
class ReadHookImage : public casacore::TempImage<float> {
public:
    using ReadHook = std::function<void(const casacore::Slicer&)>;

    ReadHookImage(const casacore::IPosition& shape, ReadHook on_read = nullptr)
        : casacore::TempImage<float>(casacore::TiledShape(shape), casacore::CoordinateUtil::defaultCoords3D()),
          _on_read(std::make_shared<ReadHook>(on_read)) {}

    // Set before the calculation starts; reads by the frame constructor are not hooked.
    void SetReadHook(ReadHook on_read) {
        *_on_read = on_read;
    }

    casacore::ImageInterface<float>* cloneII() const override {
        return new ReadHookImage(*this);
    }

protected:
    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override {
        if (*_on_read) {
            (*_on_read)(section);
        }
        return casacore::TempImage<float>::doGetSlice(buffer, section);
    }

private:
    std::shared_ptr<ReadHook> _on_read;
};

#endif // CARTA_TEST_READHOOKIMAGE_H_
