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
#ifndef FISSION_WIN32_COMPTR_HPP
#define FISSION_WIN32_COMPTR_HPP
#pragma once

#include <memory>

#include <boost/smart_ptr/intrusive_ptr.hpp>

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

#endif // FISSION_WIN32_COMPTR_HPP
