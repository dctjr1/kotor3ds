#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

class BinaryReader {
public:
    BinaryReader() = default;
    BinaryReader(const uint8_t* data, size_t size) : _data(data), _size(size), _pos(0) {}
    explicit BinaryReader(const std::vector<uint8_t>& buf)
        : _data(buf.data()), _size(buf.size()), _pos(0) {}

    size_t size() const { return _size; }
    size_t position() const { return _pos; }
    bool eof() const { return _pos >= _size; }
    bool canRead(size_t bytes) const { return _pos <= _size && (_size - _pos) >= bytes; }

    bool seek(size_t offset);
    bool skip(size_t bytes);

    uint8_t readUint8(bool* ok = nullptr);
    uint16_t readUint16LE(bool* ok = nullptr);
    uint32_t readUint32LE(bool* ok = nullptr);
    int32_t readInt32LE(bool* ok = nullptr);
    float readFloatLE(bool* ok = nullptr);

    std::string readFixedString(size_t len, bool* ok = nullptr);
    std::string readCStringAt(size_t offset, size_t maxLen, bool* ok = nullptr) const;
    std::vector<uint8_t> readBytes(size_t count, bool* ok = nullptr);
    std::vector<uint32_t> readUint32ArrayAt(size_t offset, size_t count, bool* ok = nullptr) const;
    std::vector<float> readFloatArrayAt(size_t offset, size_t count, bool* ok = nullptr) const;

    static bool readFileBytes(const std::string& path, std::vector<uint8_t>& out);
    static bool readFileSlice(const std::string& path, size_t offset, size_t size, std::vector<uint8_t>& out);

private:
    const uint8_t* _data {nullptr};
    size_t _size {0};
    size_t _pos {0};
};

} // namespace odyssey
