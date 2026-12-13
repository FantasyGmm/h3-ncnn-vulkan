// SPDX-License-Identifier: Apache-2.0
#include "async_weights.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace
{
void check(bool ok, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "reader check failed at line %d\n", line);
        std::exit(1);
    }
}
#define CHECK(expr) check((expr), __LINE__)

void read_all(const wchar_t* path, const std::vector<unsigned char>& expected)
{
    h3::AsyncWeightReader reader;
    CHECK(reader.open(path));
    CHECK(!reader.complete());
    std::vector<unsigned char> copy(expected.size() + 1);
    size_t offset = 0;
    for (size_t size : { 0, 1, 2, 3, 63, 1048577, 4194301, 7, 16777259 })
    {
        CHECK(reader.read(copy.data() + offset, size) == size);
        offset += size;
    }

    // Cross the end of the ring and request one byte past the file.
    CHECK(reader.read(copy.data() + offset, copy.size() - offset) == expected.size() - offset);
    CHECK(reader.complete());
    CHECK(reader.read(copy.data(), 1) == 0);
    CHECK(std::memcmp(copy.data(), expected.data(), expected.size()) == 0);
}
}

int main()
{
    const std::wstring name = L"weights-\u6743\u91cd-" + std::to_wstring(GetCurrentProcessId()) + L".bin";
    const wchar_t* path = name.c_str();
    h3::AsyncWeightReader missing;
    CHECK(!missing.open(path));

    std::vector<unsigned char> expected(h3::AsyncWeightReader::capacity + 4551391);
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = static_cast<unsigned char>(i * 127 + (i >> 13) + (i >> 22));

    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    CHECK(WriteFile(file, expected.data(), static_cast<DWORD>(expected.size()), &written, nullptr));
    CHECK(written == expected.size());
    CHECK(CloseHandle(file));

    std::thread other([&] { read_all(path, expected); });
    read_all(path, expected);
    other.join();

    // Early exit must drain outstanding reads and release the file.
    {
        h3::AsyncWeightReader reader;
        CHECK(reader.open(path));
        unsigned char tag[4];
        CHECK(reader.read(tag, sizeof(tag)) == sizeof(tag));
        CHECK(!reader.complete());
    }
    CHECK(DeleteFileW(path));
    return 0;
}
