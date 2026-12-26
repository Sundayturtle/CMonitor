#pragma once

#include <windows.h>
#include <objbase.h>

#include <memory>

namespace cmonitor {

class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE handle) noexcept : handle_(handle) {}

    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    HANDLE get() const noexcept { return handle_; }
    bool valid() const noexcept { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }
    explicit operator bool() const noexcept { return valid(); }

    HANDLE release() noexcept {
        HANDLE tmp = handle_;
        handle_ = nullptr;
        return tmp;
    }

    void reset(HANDLE newHandle = nullptr) noexcept {
        if (valid()) {
            CloseHandle(handle_);
        }
        handle_ = newHandle;
    }

private:
    HANDLE handle_ = nullptr;
};

class UniqueRegKey {
public:
    UniqueRegKey() noexcept = default;
    explicit UniqueRegKey(HKEY key) noexcept : key_(key) {}

    ~UniqueRegKey() noexcept { reset(); }

    UniqueRegKey(const UniqueRegKey&) = delete;
    UniqueRegKey& operator=(const UniqueRegKey&) = delete;

    UniqueRegKey(UniqueRegKey&& other) noexcept : key_(other.release()) {}
    UniqueRegKey& operator=(UniqueRegKey&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    HKEY get() const noexcept { return key_; }
    bool valid() const noexcept { return key_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    HKEY release() noexcept {
        HKEY tmp = key_;
        key_ = nullptr;
        return tmp;
    }

    void reset(HKEY newKey = nullptr) noexcept {
        if (valid()) {
            RegCloseKey(key_);
        }
        key_ = newKey;
    }

private:
    HKEY key_ = nullptr;
};

struct LocalFreeDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr) {
            LocalFree(ptr);
        }
    }
};

template <typename T = void>
using UniqueLocalPtr = std::unique_ptr<T, LocalFreeDeleter>;

struct CoTaskMemDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr) {
            CoTaskMemFree(ptr);
        }
    }
};

template <typename T = void>
using UniqueCoTaskMemPtr = std::unique_ptr<T, CoTaskMemDeleter>;

template <typename T>
class ComPtr {
public:
    ComPtr() noexcept = default;
    explicit ComPtr(T* ptr) noexcept : ptr_(ptr) {}

    ~ComPtr() noexcept { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(other.release()) {}
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    T** put() noexcept {
        reset();
        return &ptr_;
    }

    T* release() noexcept {
        T* tmp = ptr_;
        ptr_ = nullptr;
        return tmp;
    }

    void reset(T* newPtr = nullptr) noexcept {
        if (ptr_) {
            ptr_->Release();
        }
        ptr_ = newPtr;
    }

private:
    T* ptr_ = nullptr;
};

class ScopedComInit {
public:
    explicit ScopedComInit(DWORD coInit = COINIT_APARTMENTTHREADED) noexcept
        : hr_(CoInitializeEx(nullptr, coInit)) {}

    ~ScopedComInit() noexcept {
        if (hr_ == S_OK || hr_ == S_FALSE) {
            CoUninitialize();
        }
    }

    ScopedComInit(const ScopedComInit&) = delete;
    ScopedComInit& operator=(const ScopedComInit&) = delete;

    bool ok() const noexcept { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }
    HRESULT result() const noexcept { return hr_; }

private:
    HRESULT hr_ = E_FAIL;
};

class UniqueIcon {
public:
    UniqueIcon() noexcept = default;
    explicit UniqueIcon(HICON icon) noexcept : icon_(icon) {}

    ~UniqueIcon() noexcept { reset(); }

    UniqueIcon(const UniqueIcon&) = delete;
    UniqueIcon& operator=(const UniqueIcon&) = delete;

    UniqueIcon(UniqueIcon&& other) noexcept : icon_(other.release()) {}
    UniqueIcon& operator=(UniqueIcon&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    HICON get() const noexcept { return icon_; }
    bool valid() const noexcept { return icon_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    HICON release() noexcept {
        HICON tmp = icon_;
        icon_ = nullptr;
        return tmp;
    }

    void reset(HICON newIcon = nullptr) noexcept {
        if (icon_) {
            DestroyIcon(icon_);
        }
        icon_ = newIcon;
    }

private:
    HICON icon_ = nullptr;
};

class UniqueMenu {
public:
    UniqueMenu() noexcept = default;
    explicit UniqueMenu(HMENU menu) noexcept : menu_(menu) {}

    ~UniqueMenu() noexcept { reset(); }

    UniqueMenu(const UniqueMenu&) = delete;
    UniqueMenu& operator=(const UniqueMenu&) = delete;

    UniqueMenu(UniqueMenu&& other) noexcept : menu_(other.release()) {}
    UniqueMenu& operator=(UniqueMenu&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    HMENU get() const noexcept { return menu_; }
    bool valid() const noexcept { return menu_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    HMENU release() noexcept {
        HMENU tmp = menu_;
        menu_ = nullptr;
        return tmp;
    }

    void reset(HMENU newMenu = nullptr) noexcept {
        if (menu_) {
            DestroyMenu(menu_);
        }
        menu_ = newMenu;
    }

private:
    HMENU menu_ = nullptr;
};

} // namespace cmonitor
