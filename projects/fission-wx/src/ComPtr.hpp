// Copyright (c) 2026 Christopher Glover.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#ifndef FISSION_COMPTR_HPP
#define FISSION_COMPTR_HPP
#pragma once

#include <memory>

#include <boost/smart_ptr/intrusive_ptr.hpp>

// Owners for what the Windows shell hands out: ComPtr for COM objects, which
// it releases, and ComHeapPtr for memory allocated with CoTaskMemAlloc, which
// it frees. addr and com_ref give the address of the pointer they hold, for a
// function to return one through. The function's reference is taken over as
// it is, so the owner has to be empty.

struct IUnknown;

void intrusive_ptr_add_ref(IUnknown* m);
void intrusive_ptr_release(IUnknown* m);

template <typename T>
using ComPtr = boost::intrusive_ptr<T>;

template <typename T>
void** com_ref(ComPtr<T>* ptr) {
  return reinterpret_cast<void**>(ptr);
}

template <typename T>
T** addr(ComPtr<T>* ptr) {
  return reinterpret_cast<T**>(ptr);
}

#define BOOST_IID_PPV_ARGS(x) IID_PPV_ARGS(addr(x))

// Frees memory the shell allocated, for ComHeapPtr.
struct CallFree {
  template <typename T>
  void operator()(T* t) const {
    CoTaskMemFree(t);
  }
};

template <typename T>
using ComHeapPtr = std::unique_ptr<T, CallFree>;

template <typename T>
void** com_ref(ComHeapPtr<T>* ptr) {
  return reinterpret_cast<void**>(ptr);
}

template <typename T>
T** addr(ComHeapPtr<T>* ptr) {
  return reinterpret_cast<T**>(ptr);
}

#endif // FISSION_COMPTR_HPP
