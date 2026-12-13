// SPDX-License-Identifier: Apache-2.0
#pragma once

#if defined(_WIN32)
#include <datareader.h>
#include <windows.h>

#include <cstdint>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

namespace h3
{
// A DataReader has a single sequential consumer. Each instance owns its own
// file, completion events and buffers. No reference into a reused slot escapes.
class AsyncWeightReader final : public ncnn::DataReader
{
public:
    static constexpr size_t block = 4 * 1024 * 1024;
    static constexpr size_t depth = 8;
    static constexpr size_t capacity = block * depth;

    AsyncWeightReader() = default;
    AsyncWeightReader(const AsyncWeightReader&) = delete;
    AsyncWeightReader& operator=(const AsyncWeightReader&) = delete;

    ~AsyncWeightReader() override
    {
        if (file_ != INVALID_HANDLE_VALUE)
        {
            CancelIoEx(file_, nullptr);
            for (auto& slot : slots_)
            {
                DWORD ignored;
                if (slot.pending)
                    GetOverlappedResult(file_, &slot.io, &ignored, TRUE);
                if (slot.io.hEvent)
                    CloseHandle(slot.io.hEvent);
            }
            CloseHandle(file_);
        }
        if (memory_)
            VirtualFree(memory_, 0, MEM_RELEASE);
    }

    bool open(const char* path)
    {
        // Use the same code page as the current Windows CLI.
        const int length = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
        if (length <= 0)
            return false;
        std::unique_ptr<wchar_t[]> wide(new (std::nothrow) wchar_t[length]);
        if (!wide || !MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, path, -1, wide.get(), length))
            return false;
        return open(wide.get());
    }

    bool open(const wchar_t* path)
    {
        if (file_ != INVALID_HANDLE_VALUE)
            return false;
        file_ = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        LARGE_INTEGER length;
        if (file_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(file_, &length) || length.QuadPart <= 0)
            return false;

        size_ = static_cast<uint64_t>(length.QuadPart);
        memory_ = static_cast<unsigned char*>(VirtualAlloc(nullptr, capacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!memory_)
            return false;
        for (size_t i = 0; i < depth && issued_ < size_; ++i)
        {
            auto& slot = slots_[i];
            slot.data = memory_ + block * i;
            slot.io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!slot.io.hEvent || !issue(slot))
                return false;
        }
        return true;
    }

    size_t read(void* dst, size_t count) const override
    {
        size_t bytes = 0;
        while (!failed_ && bytes < count && consumed_ < size_)
        {
            Slot& slot = slots_[head_];
            if (slot.pending)
            {
                DWORD n = 0;
                const bool ok = GetOverlappedResult(file_, &slot.io, &n, TRUE) != FALSE;
                slot.pending = false;
                if (!ok || n != slot.size)
                {
                    failed_ = true;
                    break;
                }
            }
            const size_t n = (std::min)(count - bytes, slot.size - slot.offset);
            std::memcpy(static_cast<unsigned char*>(dst) + bytes, slot.data + slot.offset, n);
            slot.offset += n;
            consumed_ += n;
            bytes += n;
            if (slot.offset == slot.size)
            {
                if (issued_ < size_ && !issue(slot))
                    failed_ = true;
                head_ = (head_ + 1) % depth;
            }
        }
        return bytes;
    }

    bool complete() const
    {
        return !failed_ && consumed_ == size_;
    }

private:
    struct Slot
    {
        OVERLAPPED io {};
        unsigned char* data = nullptr;
        size_t offset = 0;
        size_t size = 0;
        bool pending = false;
    };

    bool issue(Slot& slot) const
    {
        HANDLE event = slot.io.hEvent;
        slot.io = {};
        slot.io.hEvent = event;
        slot.io.Offset = static_cast<DWORD>(issued_);
        slot.io.OffsetHigh = static_cast<DWORD>(issued_ >> 32);
        slot.offset = 0;
        slot.size = static_cast<size_t>(std::min<uint64_t>(block, size_ - issued_));
        if (!ReadFile(file_, slot.data, static_cast<DWORD>(slot.size), nullptr, &slot.io)
            && GetLastError() != ERROR_IO_PENDING)
            return false;
        slot.pending = true;
        issued_ += slot.size;
        return true;
    }

    HANDLE file_ = INVALID_HANDLE_VALUE;
    unsigned char* memory_ = nullptr;
    uint64_t size_ = 0;
    mutable uint64_t issued_ = 0;
    mutable uint64_t consumed_ = 0;
    mutable size_t head_ = 0;
    mutable Slot slots_[depth];
    mutable bool failed_ = false;
};
}
#endif
