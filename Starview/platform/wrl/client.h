#pragma once
// ============================================================================
// wrl/client.h — Microsoft::WRL::ComPtr shim for the Linux port.
// Implements the subset used by the core: Get, GetAddressOf, operator&,
// Reset, Detach, Attach, As, CopyTo, operator bool, operator->, ResetAndGetAddressOf.
// ============================================================================
#ifndef SV_WRL_CLIENT_H
#define SV_WRL_CLIENT_H

#include "../sv_compat.h"
#include <utility>

namespace Microsoft { namespace WRL {

template <typename T>
class ComPtr {
public:
    ComPtr() noexcept : ptr_(nullptr) {}
    ComPtr(std::nullptr_t) noexcept : ptr_(nullptr) {}
    ComPtr(T* p) noexcept : ptr_(p) { if (ptr_) ptr_->AddRef(); }
    ComPtr(const ComPtr& o) noexcept : ptr_(o.ptr_) { if (ptr_) ptr_->AddRef(); }
    template <typename U>
    ComPtr(const ComPtr<U>& o) noexcept : ptr_(o.Get()) { if (ptr_) ptr_->AddRef(); }
    ComPtr(ComPtr&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
    template <typename U>
    ComPtr(ComPtr<U>&& o) noexcept : ptr_(o.Get()) { o.Detach(); }
    ~ComPtr() { InternalRelease(); }

    ComPtr& operator=(std::nullptr_t) noexcept { InternalRelease(); return *this; }
    ComPtr& operator=(T* p) noexcept {
        if (p) p->AddRef();
        InternalRelease();
        ptr_ = p;
        return *this;
    }
    ComPtr& operator=(const ComPtr& o) noexcept {
        if (this != &o) {
            if (o.ptr_) o.ptr_->AddRef();
            InternalRelease();
            ptr_ = o.ptr_;
        }
        return *this;
    }
    template <typename U>
    ComPtr& operator=(const ComPtr<U>& o) noexcept {
        T* p = o.Get();
        if (p) p->AddRef();
        InternalRelease();
        ptr_ = p;
        return *this;
    }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (static_cast<void*>(this) != static_cast<void*>(&o)) {
            InternalRelease(); ptr_ = o.ptr_; o.ptr_ = nullptr;
        }
        return *this;
    }
    template <typename U>
    ComPtr& operator=(ComPtr<U>&& o) noexcept {
        InternalRelease();
        ptr_ = o.Detach();
        return *this;
    }

    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    T& operator*() const noexcept { return *ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    // Address-of for out-params: releases current value first (WRL semantics
    // for GetAddressOf is *without* release; & and ReleaseAndGetAddressOf release).
    T** GetAddressOf() noexcept { return &ptr_; }
    T** ReleaseAndGetAddressOf() noexcept { InternalRelease(); return &ptr_; }
    T** operator&() noexcept { InternalRelease(); return &ptr_; }
    T* const* GetAddressOf() const noexcept { return &ptr_; }

    T* Detach() noexcept { T* p = ptr_; ptr_ = nullptr; return p; }
    void Attach(T* p) noexcept { InternalRelease(); ptr_ = p; } // takes ownership, no AddRef
    void Reset() noexcept { InternalRelease(); }

    HRESULT As(ComPtr* out) const noexcept {
        if (!out) return E_POINTER;
        if (!ptr_) { out->Reset(); return E_POINTER; }
        return ptr_->QueryInterface(iid_of<T>(), reinterpret_cast<void**>(out->ReleaseAndGetAddressOf()));
    }
    template <typename U>
    HRESULT As(ComPtr<U>* out) const noexcept {
        if (!out) return E_POINTER;
        if (!ptr_) { out->Reset(); return E_POINTER; }
        return ptr_->QueryInterface(iid_of<U>(), reinterpret_cast<void**>(out->ReleaseAndGetAddressOf()));
    }
    // Raw-pointer overload: WRL supports As(&rawPtr) via operator& semantics.
    template <typename U>
    HRESULT As(U** out) const noexcept {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!ptr_) return E_POINTER;
        return ptr_->QueryInterface(iid_of<U>(), reinterpret_cast<void**>(out));
    }
    HRESULT CopyTo(T** out) const noexcept {
        if (!out) return E_POINTER;
        *out = ptr_;
        if (ptr_) ptr_->AddRef();
        return S_OK;
    }
    template <typename U>
    HRESULT CopyTo(U** out) const noexcept {
        if (!out) return E_POINTER;
        if (!ptr_) { *out = nullptr; return S_OK; }
        return ptr_->QueryInterface(iid_of<U>(), reinterpret_cast<void**>(out));
    }

    void Swap(ComPtr& o) noexcept { T* t = ptr_; ptr_ = o.ptr_; o.ptr_ = t; }

private:
    void InternalRelease() noexcept {
        if (ptr_) { ptr_->Release(); ptr_ = nullptr; }
    }
    T* ptr_;
};

template <typename T> bool operator==(const ComPtr<T>& a, std::nullptr_t) noexcept { return !a; }
template <typename T> bool operator==(std::nullptr_t, const ComPtr<T>& b) noexcept { return !b; }
template <typename T> bool operator!=(const ComPtr<T>& a, std::nullptr_t) noexcept { return (bool)a; }
template <typename T> bool operator!=(std::nullptr_t, const ComPtr<T>& b) noexcept { return (bool)b; }

}} // namespace Microsoft::WRL

#endif // SV_WRL_CLIENT_H