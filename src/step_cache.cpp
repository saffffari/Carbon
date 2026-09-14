#include "step_cache.hpp"

#include "step_loader.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace photon {

namespace {

using Clock = std::chrono::steady_clock;
using Digest = std::array<unsigned char, 32>;

constexpr std::array<unsigned char, 8> kCacheMagic{
    'C', 'S', 'T', 'P', 'M', 'S', 'H', '3'};
constexpr std::array<unsigned char, 8> kFingerprintMagic{
    'C', 'S', 'T', 'P', 'F', 'P', 'R', '1'};
constexpr std::uint32_t kCacheFormat = 3;
constexpr std::uint32_t kCacheHeaderBytes = 160;
constexpr std::uint32_t kFingerprintBytes = 152;

void append_diagnostic(std::string* dst, std::string_view message) {
    if (!dst || message.empty()) return;
    if (!dst->empty()) dst->append("; ");
    dst->append(message);
}

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class Sha256 {
public:
    void update(const void* data, std::size_t count) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        total_bytes_ += count;
        while (count > 0) {
            const std::size_t copied = std::min(count, block_.size() - used_);
            std::copy_n(bytes, copied,
                        block_.begin() + static_cast<std::ptrdiff_t>(used_));
            bytes += copied;
            count -= copied;
            used_ += copied;
            if (used_ == block_.size()) {
                transform(block_.data());
                used_ = 0;
            }
        }
    }

    Digest finish() {
        const std::uint64_t bit_count = total_bytes_ * 8;
        block_[used_++] = 0x80;
        if (used_ > 56) {
            std::fill(block_.begin() + static_cast<std::ptrdiff_t>(used_),
                      block_.end(), 0);
            transform(block_.data());
            used_ = 0;
        }
        std::fill(block_.begin() + static_cast<std::ptrdiff_t>(used_),
                  block_.begin() + 56, 0);
        for (unsigned i = 0; i < 8; ++i)
            block_[63 - i] = static_cast<unsigned char>(bit_count >> (i * 8));
        transform(block_.data());

        Digest digest{};
        for (std::size_t i = 0; i < state_.size(); ++i) {
            digest[i * 4] = static_cast<unsigned char>(state_[i] >> 24);
            digest[i * 4 + 1] = static_cast<unsigned char>(state_[i] >> 16);
            digest[i * 4 + 2] = static_cast<unsigned char>(state_[i] >> 8);
            digest[i * 4 + 3] = static_cast<unsigned char>(state_[i]);
        }
        return digest;
    }

private:
    static std::uint32_t rotate_right(std::uint32_t value, unsigned amount) {
        return (value >> amount) | (value << (32 - amount));
    }

    void transform(const unsigned char* block) {
        static constexpr std::array<std::uint32_t, 64> constants{
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
            0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
            0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
            0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
            0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
            0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
            0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
            0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
            0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        std::array<std::uint32_t, 64> words{};
        for (unsigned i = 0; i < 16; ++i) {
            const unsigned offset = i * 4;
            words[i] = (static_cast<std::uint32_t>(block[offset]) << 24) |
                       (static_cast<std::uint32_t>(block[offset + 1]) << 16) |
                       (static_cast<std::uint32_t>(block[offset + 2]) << 8) |
                       static_cast<std::uint32_t>(block[offset + 3]);
        }
        for (unsigned i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotate_right(words[i - 15], 7) ^
                                     rotate_right(words[i - 15], 18) ^
                                     (words[i - 15] >> 3);
            const std::uint32_t s1 = rotate_right(words[i - 2], 17) ^
                                     rotate_right(words[i - 2], 19) ^
                                     (words[i - 2] >> 10);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }

        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (unsigned i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^
                                     rotate_right(e, 25);
            const std::uint32_t choice = (e & f) ^ (~e & g);
            const std::uint32_t temp1 = h + s1 + choice + constants[i] + words[i];
            const std::uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^
                                     rotate_right(a, 22);
            const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_{
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::array<unsigned char, 64> block_{};
    std::size_t used_ = 0;
    std::uint64_t total_bytes_ = 0;
};

Digest digest_bytes(const void* data, std::size_t size) {
    Sha256 hash;
    hash.update(data, size);
    return hash.finish();
}

Digest digest_text(std::string_view value) {
    return digest_bytes(value.data(), value.size());
}

std::string hex_digest(const Digest& digest) {
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (unsigned char byte : digest) out << std::setw(2) << (unsigned)byte;
    return out.str();
}

void put_u32(unsigned char* dst, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        dst[i] = static_cast<unsigned char>(value >> (i * 8));
}

void put_u64(unsigned char* dst, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        dst[i] = static_cast<unsigned char>(value >> (i * 8));
}

std::uint32_t get_u32(const unsigned char* src) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<std::uint32_t>(src[i]) << (i * 8);
    return value;
}

std::uint64_t get_u64(const unsigned char* src) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(src[i]) << (i * 8);
    return value;
}

// Cache payload integrity is an accidental-corruption boundary, not a trust
// boundary: source addressing remains SHA-256. Two independently seeded
// xxHash64 streams give a fast deterministic 128-bit payload digest, then the
// SHA-256 entry digest authenticates it together with every identity/count
// field in the header.
class XxHash64 {
public:
    explicit XxHash64(std::uint64_t seed) : seed_(seed) {
        v1_ = seed + kPrime1 + kPrime2;
        v2_ = seed + kPrime2;
        v3_ = seed;
        v4_ = seed - kPrime1;
    }

    void update(const void* data, std::size_t size) {
        const auto* input = static_cast<const unsigned char*>(data);
        total_ += size;
        if (memory_size_ + size < memory_.size()) {
            std::memcpy(memory_.data() + memory_size_, input, size);
            memory_size_ += size;
            return;
        }
        if (memory_size_ != 0) {
            const std::size_t fill = memory_.size() - memory_size_;
            std::memcpy(memory_.data() + memory_size_, input, fill);
            process(memory_.data());
            input += fill;
            size -= fill;
            memory_size_ = 0;
        }
        while (size >= memory_.size()) {
            process(input);
            input += memory_.size();
            size -= memory_.size();
        }
        if (size != 0) {
            std::memcpy(memory_.data(), input, size);
            memory_size_ = size;
        }
    }

    std::uint64_t finish() const {
        std::uint64_t hash = 0;
        if (total_ >= 32) {
            hash = rotate_left(v1_, 1) + rotate_left(v2_, 7) +
                   rotate_left(v3_, 12) + rotate_left(v4_, 18);
            hash = merge_round(hash, v1_);
            hash = merge_round(hash, v2_);
            hash = merge_round(hash, v3_);
            hash = merge_round(hash, v4_);
        } else {
            hash = seed_ + kPrime5;
        }
        hash += total_;
        const unsigned char* cursor = memory_.data();
        const unsigned char* end = cursor + memory_size_;
        while (cursor + 8 <= end) {
            const std::uint64_t lane = round(0, read64(cursor));
            hash ^= lane;
            hash = rotate_left(hash, 27) * kPrime1 + kPrime4;
            cursor += 8;
        }
        if (cursor + 4 <= end) {
            hash ^= static_cast<std::uint64_t>(read32(cursor)) * kPrime1;
            hash = rotate_left(hash, 23) * kPrime2 + kPrime3;
            cursor += 4;
        }
        while (cursor < end) {
            hash ^= static_cast<std::uint64_t>(*cursor++) * kPrime5;
            hash = rotate_left(hash, 11) * kPrime1;
        }
        hash ^= hash >> 33;
        hash *= kPrime2;
        hash ^= hash >> 29;
        hash *= kPrime3;
        hash ^= hash >> 32;
        return hash;
    }

private:
    static constexpr std::uint64_t kPrime1 = 11400714785074694791ull;
    static constexpr std::uint64_t kPrime2 = 14029467366897019727ull;
    static constexpr std::uint64_t kPrime3 = 1609587929392839161ull;
    static constexpr std::uint64_t kPrime4 = 9650029242287828579ull;
    static constexpr std::uint64_t kPrime5 = 2870177450012600261ull;

    static std::uint64_t rotate_left(std::uint64_t value, unsigned amount) {
        return (value << amount) | (value >> (64 - amount));
    }
    static std::uint32_t read32(const unsigned char* data) {
        return get_u32(data);
    }
    static std::uint64_t read64(const unsigned char* data) {
        return get_u64(data);
    }
    static std::uint64_t round(std::uint64_t acc, std::uint64_t input) {
        acc += input * kPrime2;
        acc = rotate_left(acc, 31);
        return acc * kPrime1;
    }
    static std::uint64_t merge_round(std::uint64_t acc, std::uint64_t value) {
        acc ^= round(0, value);
        return acc * kPrime1 + kPrime4;
    }
    void process(const unsigned char* block) {
        v1_ = round(v1_, read64(block));
        v2_ = round(v2_, read64(block + 8));
        v3_ = round(v3_, read64(block + 16));
        v4_ = round(v4_, read64(block + 24));
    }

    std::uint64_t seed_ = 0;
    std::uint64_t total_ = 0;
    std::uint64_t v1_ = 0, v2_ = 0, v3_ = 0, v4_ = 0;
    std::array<unsigned char, 32> memory_{};
    std::size_t memory_size_ = 0;
};

constexpr std::uint64_t kPayloadSeed0 = 0x2d06800538d394c2ull;
constexpr std::uint64_t kPayloadSeed1 = 0x9e3779b185ebca87ull;

Digest payload_digest(std::uint64_t first, std::uint64_t second,
                      std::uint64_t size) {
    Digest digest{};
    put_u64(digest.data(), first);
    put_u64(digest.data() + 8, second);
    put_u64(digest.data() + 16,
            first ^ std::rotl(second, 17) ^ size);
    put_u64(digest.data() + 24,
            second ^ std::rotl(first, 31) ^ 0xd6e8feb86659fd93ull);
    return digest;
}

Digest payload_digest(const void* data, std::size_t size) {
    XxHash64 first(kPayloadSeed0), second(kPayloadSeed1);
    first.update(data, size);
    second.update(data, size);
    return payload_digest(first.finish(), second.finish(), size);
}

struct SourceStamp {
    std::uint64_t size = 0;
    std::uint64_t mtime_ns = 0;
    std::uint64_t ctime_ns = 0;
    std::uint64_t device = 0;
    std::uint64_t inode = 0;

    bool operator==(const SourceStamp&) const = default;
};

bool source_stamp(const std::filesystem::path& path, SourceStamp* out,
                  std::string* diagnostic) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        if (diagnostic) *diagnostic = "source is not a readable regular file";
        return false;
    }
    out->size = std::filesystem::file_size(path, ec);
    if (ec) {
        if (diagnostic) *diagnostic = "cannot stat source size: " + ec.message();
        return false;
    }
    const auto modified = std::filesystem::last_write_time(path, ec);
    if (!ec)
        out->mtime_ns = static_cast<std::uint64_t>(modified.time_since_epoch().count());

#if defined(__unix__) || defined(__APPLE__)
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0) {
        out->size = static_cast<std::uint64_t>(st.st_size);
        out->device = static_cast<std::uint64_t>(st.st_dev);
        out->inode = static_cast<std::uint64_t>(st.st_ino);
#if defined(__APPLE__)
        out->mtime_ns = static_cast<std::uint64_t>(st.st_mtimespec.tv_sec) * 1000000000ull +
                        static_cast<std::uint64_t>(st.st_mtimespec.tv_nsec);
        out->ctime_ns = static_cast<std::uint64_t>(st.st_ctimespec.tv_sec) * 1000000000ull +
                        static_cast<std::uint64_t>(st.st_ctimespec.tv_nsec);
#else
        out->mtime_ns = static_cast<std::uint64_t>(st.st_mtim.tv_sec) * 1000000000ull +
                        static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
        out->ctime_ns = static_cast<std::uint64_t>(st.st_ctim.tv_sec) * 1000000000ull +
                        static_cast<std::uint64_t>(st.st_ctim.tv_nsec);
#endif
    }
#endif
    return true;
}

std::filesystem::path normalized_source_path(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path normalized = std::filesystem::weakly_canonical(path, ec);
    if (!ec) return normalized;
    normalized = std::filesystem::absolute(path, ec);
    return ec ? path.lexically_normal() : normalized.lexically_normal();
}

std::filesystem::path temporary_sibling(const std::filesystem::path& target) {
    static std::atomic<std::uint64_t> sequence{0};
#if defined(__unix__) || defined(__APPLE__)
    const auto process = static_cast<std::uint64_t>(::getpid());
#else
    const auto process = 0ull;
#endif
    return target.string() + ".tmp." + std::to_string(process) + "." +
           std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
}

std::filesystem::path temporary_cache_object(const std::filesystem::path& root,
                                             const std::filesystem::path& target) {
    static std::atomic<std::uint64_t> sequence{0};
#if defined(__unix__) || defined(__APPLE__)
    const auto process = static_cast<std::uint64_t>(::getpid());
#else
    const auto process = 0ull;
#endif
    return root / "tmp" /
           (target.filename().string() + ".tmp." + std::to_string(process) + "." +
            std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
}

bool atomically_publish(const std::filesystem::path& temporary,
                        const std::filesystem::path& target,
                        std::string* diagnostic) {
    std::error_code ec;
    std::filesystem::rename(temporary, target, ec);
    if (!ec) return true;
    const std::string rename_error = ec.message();
    std::filesystem::remove(temporary, ec);
    if (diagnostic) *diagnostic = "cache publish failed: " + rename_error;
    return false;
}

std::filesystem::path fingerprint_path(const std::filesystem::path& root,
                                       const Digest& path_digest) {
    const std::string hex = hex_digest(path_digest);
    return root / "source-index" / hex.substr(0, 2) / (hex + ".fingerprint");
}

bool read_fingerprint(const std::filesystem::path& path,
                      const Digest& expected_path_digest,
                      const SourceStamp& expected_stamp, Digest* content_digest) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) != kFingerprintBytes || ec) return false;
    std::array<unsigned char, kFingerprintBytes> bytes{};
    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    if (!input || !std::equal(kFingerprintMagic.begin(), kFingerprintMagic.end(),
                              bytes.begin()) ||
        get_u32(bytes.data() + 8) != kCacheFormat ||
        get_u32(bytes.data() + 12) != kFingerprintBytes ||
        !std::equal(expected_path_digest.begin(), expected_path_digest.end(),
                    bytes.begin() + 16))
        return false;

    SourceStamp stored;
    stored.size = get_u64(bytes.data() + 80);
    stored.mtime_ns = get_u64(bytes.data() + 88);
    stored.ctime_ns = get_u64(bytes.data() + 96);
    stored.device = get_u64(bytes.data() + 104);
    stored.inode = get_u64(bytes.data() + 112);
    if (!(stored == expected_stamp)) return false;
    const Digest checksum = digest_bytes(bytes.data(), 120);
    if (!std::equal(checksum.begin(), checksum.end(), bytes.begin() + 120)) return false;
    std::copy_n(bytes.begin() + 48, content_digest->size(), content_digest->begin());
    return true;
}

bool write_fingerprint(const std::filesystem::path& path,
                       const Digest& path_digest, const Digest& content_digest,
                       const SourceStamp& stamp, std::string* diagnostic) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        if (diagnostic) *diagnostic = "cannot create fingerprint directory: " + ec.message();
        return false;
    }
    std::array<unsigned char, kFingerprintBytes> bytes{};
    std::copy(kFingerprintMagic.begin(), kFingerprintMagic.end(), bytes.begin());
    put_u32(bytes.data() + 8, kCacheFormat);
    put_u32(bytes.data() + 12, kFingerprintBytes);
    std::copy(path_digest.begin(), path_digest.end(), bytes.begin() + 16);
    std::copy(content_digest.begin(), content_digest.end(), bytes.begin() + 48);
    put_u64(bytes.data() + 80, stamp.size);
    put_u64(bytes.data() + 88, stamp.mtime_ns);
    put_u64(bytes.data() + 96, stamp.ctime_ns);
    put_u64(bytes.data() + 104, stamp.device);
    put_u64(bytes.data() + 112, stamp.inode);
    const Digest checksum = digest_bytes(bytes.data(), 120);
    std::copy(checksum.begin(), checksum.end(), bytes.begin() + 120);

    const std::filesystem::path temporary = temporary_sibling(path);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        output.flush();
        if (!output) {
            std::filesystem::remove(temporary, ec);
            if (diagnostic) *diagnostic = "cannot write source fingerprint";
            return false;
        }
    }
    return atomically_publish(temporary, path, diagnostic);
}

bool hash_source_file(const std::filesystem::path& path, Digest* digest,
                      std::string* diagnostic) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (diagnostic) *diagnostic = "cannot read source while fingerprinting";
        return false;
    }
    Sha256 hash;
    std::array<unsigned char, 1024 * 1024> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
        const std::streamsize count = input.gcount();
        if (count > 0) hash.update(buffer.data(), static_cast<std::size_t>(count));
    }
    if (!input.eof()) {
        if (diagnostic) *diagnostic = "source read failed while fingerprinting";
        return false;
    }
    *digest = hash.finish();
    return true;
}

bool source_digest(const std::filesystem::path& source,
                   const std::filesystem::path& root, Digest* digest,
                   SourceStamp* stamp, bool* stamp_valid, bool* reused, bool* changed,
                   std::string* diagnostic) {
    *stamp_valid = false;
    *changed = false;
    if (!source_stamp(source, stamp, diagnostic)) return false;
    *stamp_valid = true;
    const std::string normalized = normalized_source_path(source).string();
    const Digest path_digest = digest_text(normalized);
    const std::filesystem::path index = fingerprint_path(root, path_digest);
    const bool index_hit = read_fingerprint(index, path_digest, *stamp, digest);
    *reused = index_hit;
    if (!index_hit && !hash_source_file(source, digest, diagnostic)) return false;

    SourceStamp after;
    std::string restat_error;
    if (!source_stamp(source, &after, &restat_error)) {
        append_diagnostic(diagnostic, restat_error);
        return false;
    }
    if (!(after == *stamp)) {
        *changed = true;
        append_diagnostic(diagnostic, "source changed while fingerprinting");
        return false;
    }
    *stamp = after;
    if (!index_hit) {
        std::string index_error;
        if (!write_fingerprint(index, path_digest, *digest, *stamp, &index_error))
            append_diagnostic(diagnostic, index_error);
    }
    return true;
}

bool source_matches_stamp(const std::filesystem::path& source,
                          const SourceStamp& expected,
                          std::string* diagnostic) {
    SourceStamp actual;
    std::string stamp_error;
    if (!source_stamp(source, &actual, &stamp_error)) {
        append_diagnostic(diagnostic, stamp_error);
        return false;
    }
    if (!(actual == expected)) {
        append_diagnostic(diagnostic, "source changed during STEP import");
        return false;
    }
    return true;
}

enum class ContentCheck { Match, Changed, Unavailable };

ContentCheck source_matches_content(const std::filesystem::path& source,
                                    const SourceStamp& expected_stamp,
                                    const Digest& expected_digest,
                                    std::string* diagnostic) {
    if (!source_matches_stamp(source, expected_stamp, diagnostic))
        return ContentCheck::Changed;
    Digest actual_digest{};
    std::string hash_error;
    if (!hash_source_file(source, &actual_digest, &hash_error)) {
        append_diagnostic(diagnostic, hash_error);
        return ContentCheck::Unavailable;
    }
    if (!source_matches_stamp(source, expected_stamp, diagnostic) ||
        actual_digest != expected_digest) {
        append_diagnostic(diagnostic, "source content changed during STEP import");
        return ContentCheck::Changed;
    }
    return ContentCheck::Match;
}

Digest schema_digest(const StepCacheOptions& options) {
    std::string material = "cache-format=" + std::to_string(kCacheFormat);
    material.push_back('\0');
    material += options.schema;
    material.push_back('\0');
    material += options.loader_options;
    return digest_text(material);
}

Digest cache_key(const Digest& source, const Digest& schema) {
    Sha256 hash;
    static constexpr std::string_view domain = "carbon-step-mesh-cache-key";
    hash.update(domain.data(), domain.size());
    hash.update(source.data(), source.size());
    hash.update(schema.data(), schema.size());
    return hash.finish();
}

Digest entry_digest(const Digest& source, const Digest& schema,
                    const Digest& payload, std::uint64_t source_size,
                    std::uint64_t payload_size, std::uint32_t nv,
                    std::uint32_t nt, std::uint32_t nf, std::uint32_t ne,
                    std::uint32_t sc) {
    Sha256 hash;
    static constexpr std::string_view domain = "carbon-step-mesh-entry-v3";
    hash.update(domain.data(), domain.size());
    hash.update(source.data(), source.size());
    hash.update(schema.data(), schema.size());
    hash.update(payload.data(), payload.size());
    std::array<unsigned char, 36> metadata{};
    put_u64(metadata.data(), source_size);
    put_u64(metadata.data() + 8, payload_size);
    put_u32(metadata.data() + 16, nv);
    put_u32(metadata.data() + 20, nt);
    put_u32(metadata.data() + 24, nf);
    put_u32(metadata.data() + 28, ne);
    put_u32(metadata.data() + 32, sc);
    hash.update(metadata.data(), metadata.size());
    return hash.finish();
}

std::filesystem::path cache_object_path(const std::filesystem::path& root,
                                        const Digest& key) {
    const std::string hex = hex_digest(key);
    return root / "objects" / hex.substr(0, 2) / (hex + ".cstepmesh");
}

bool checked_add(std::uint64_t a, std::uint64_t b, std::uint64_t* out) {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) return false;
    *out = a + b;
    return true;
}

bool checked_mul(std::uint64_t a, std::uint64_t b, std::uint64_t* out) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) return false;
    *out = a * b;
    return true;
}

bool serialized_payload_size(const EditMesh& mesh, std::uint64_t* out) {
    std::uint64_t total = 24; // bmin + bmax
    auto add_product = [&](std::uint64_t count, std::uint64_t size) {
        std::uint64_t product = 0;
        return checked_mul(count, size, &product) && checked_add(total, product, &total);
    };
    if (!add_product(mesh.pos.size(), 12) ||
        !add_product(mesh.tris.size(), 12 + 1 + 4 + 4) ||
        !add_product(mesh.faces.size(), 36) ||
        !add_product(mesh.edges.size(), 20))
        return false;
    for (const EditMesh::Face& face : mesh.faces)
        if (!add_product(face.tris.size(), 4)) return false;
    *out = total;
    return true;
}

class PayloadWriter {
public:
    explicit PayloadWriter(std::ofstream* output)
        : output_(output), first_(kPayloadSeed0), second_(kPayloadSeed1),
          buffer_(1024 * 1024) {}

    bool bytes(const void* data, std::size_t size) {
        first_.update(data, size);
        second_.update(data, size);
        count_ += size;
        const auto* source = static_cast<const unsigned char*>(data);
        while (size > 0) {
            if (used_ == buffer_.size() && !flush()) return false;
            const std::size_t copied = std::min(size, buffer_.size() - used_);
            std::memcpy(buffer_.data() + used_, source, copied);
            used_ += copied;
            source += copied;
            size -= copied;
        }
        return good_;
    }
    bool u8(std::uint8_t value) { return bytes(&value, 1); }
    bool u32(std::uint32_t value) {
        std::array<unsigned char, 4> data{};
        put_u32(data.data(), value);
        return bytes(data.data(), data.size());
    }
    bool f32(float value) { return u32(std::bit_cast<std::uint32_t>(value)); }
    bool vec3(const glm::vec3& value) {
        return f32(value.x) && f32(value.y) && f32(value.z);
    }
    Digest finish() {
        flush();
        return payload_digest(first_.finish(), second_.finish(), count_);
    }
    std::uint64_t count() const { return count_; }
    bool good() const { return good_; }

private:
    bool flush() {
        if (!good_ || used_ == 0) return good_;
        output_->write(reinterpret_cast<const char*>(buffer_.data()),
                       static_cast<std::streamsize>(used_));
        good_ = static_cast<bool>(*output_);
        used_ = 0;
        return good_;
    }

    std::ofstream* output_;
    XxHash64 first_;
    XxHash64 second_;
    std::vector<unsigned char> buffer_;
    std::size_t used_ = 0;
    std::uint64_t count_ = 0;
    bool good_ = true;
};

class PayloadReader {
public:
    PayloadReader(std::ifstream* input, std::uint64_t remaining)
        : input_(input), first_(kPayloadSeed0), second_(kPayloadSeed1),
          remaining_(remaining), total_(remaining) {
        // A single bounded read removes millions of tiny decode-time stream
        // and hash calls for ordinary/large CAD assets. Above this threshold,
        // retain the 1 MiB streaming path instead of duplicating hundreds of
        // megabytes of resident memory.
        constexpr std::uint64_t kBulkDecodeLimit = 256ull * 1024 * 1024;
        if (remaining <= kBulkDecodeLimit) {
            try {
                bulk_.resize(static_cast<std::size_t>(remaining));
            } catch (const std::bad_alloc&) {
                bulk_.clear();
            }
            if (!bulk_.empty()) {
                input_->read(reinterpret_cast<char*>(bulk_.data()),
                             static_cast<std::streamsize>(bulk_.size()));
                bulk_mode_ = static_cast<bool>(*input_);
                good_ = bulk_mode_;
            }
        }
        if (!bulk_mode_) buffer_.resize(1024 * 1024);
    }

    bool bytes(void* data, std::size_t size) {
        if (!good_ || size > remaining_) return false;
        auto* destination = static_cast<unsigned char*>(data);
        if (bulk_mode_) {
            std::memcpy(destination, bulk_.data() + bulk_cursor_, size);
            bulk_cursor_ += size;
            remaining_ -= size;
            return true;
        }
        while (size > 0) {
            if (cursor_ == available_ && !refill()) return false;
            const std::size_t copied = std::min(size, available_ - cursor_);
            std::memcpy(destination, buffer_.data() + cursor_, copied);
            first_.update(buffer_.data() + cursor_, copied);
            second_.update(buffer_.data() + cursor_, copied);
            cursor_ += copied;
            destination += copied;
            size -= copied;
            remaining_ -= copied;
        }
        return true;
    }
    bool u8(std::uint8_t* value) {
        if (bulk_mode_) {
            if (!good_ || remaining_ < 1) return false;
            *value = bulk_[bulk_cursor_++];
            --remaining_;
            return true;
        }
        return bytes(value, 1);
    }
    bool u32(std::uint32_t* value) {
        if (bulk_mode_) {
            if (!good_ || remaining_ < 4) return false;
            *value = get_u32(bulk_.data() + bulk_cursor_);
            bulk_cursor_ += 4;
            remaining_ -= 4;
            return true;
        }
        std::array<unsigned char, 4> data{};
        if (!bytes(data.data(), data.size())) return false;
        *value = get_u32(data.data());
        return true;
    }
    bool f32(float* value) {
        std::uint32_t bits = 0;
        if (!u32(&bits)) return false;
        *value = std::bit_cast<float>(bits);
        return true;
    }
    bool vec3(glm::vec3* value) {
        return f32(&value->x) && f32(&value->y) && f32(&value->z);
    }
    Digest finish() {
        if (bulk_mode_) return payload_digest(bulk_.data(), bulk_.size());
        return payload_digest(first_.finish(), second_.finish(), total_);
    }
    std::uint64_t remaining() const { return remaining_; }

private:
    bool refill() {
        const std::size_t wanted = static_cast<std::size_t>(
            std::min<std::uint64_t>(buffer_.size(), remaining_));
        if (wanted == 0) return false;
        input_->read(reinterpret_cast<char*>(buffer_.data()),
                     static_cast<std::streamsize>(wanted));
        if (!*input_) return false;
        cursor_ = 0;
        available_ = wanted;
        return true;
    }

    std::ifstream* input_;
    XxHash64 first_;
    XxHash64 second_;
    std::uint64_t remaining_;
    std::uint64_t total_;
    std::vector<unsigned char> buffer_;
    std::vector<unsigned char> bulk_;
    std::size_t bulk_cursor_ = 0;
    std::size_t cursor_ = 0;
    std::size_t available_ = 0;
    bool bulk_mode_ = false;
    bool good_ = true;
};

bool finite_vec3(const glm::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool triangle_has_edge(const glm::uvec3& tri, std::uint32_t a, std::uint32_t b) {
    const std::uint32_t v[3] = {tri.x, tri.y, tri.z};
    for (unsigned i = 0; i < 3; ++i)
        if ((v[i] == a && v[(i + 1) % 3] == b) ||
            (v[i] == b && v[(i + 1) % 3] == a))
            return true;
    return false;
}

bool validate_cached_mesh(const EditMesh& mesh, std::string* diagnostic) {
    const std::size_t nv = mesh.pos.size(), nt = mesh.tris.size();
    if (nv == 0 || nt == 0 || mesh.tri_material.size() != nt ||
        mesh.tri_solid.size() != nt || mesh.tri_face.size() != nt ||
        mesh.faces.empty() || mesh.solid_count == 0) {
        if (diagnostic) *diagnostic = "cached mesh cardinalities are inconsistent";
        return false;
    }
    for (const glm::vec3& position : mesh.pos)
        if (!finite_vec3(position)) {
            if (diagnostic) *diagnostic = "cached mesh contains non-finite positions";
            return false;
        }
    for (std::size_t t = 0; t < nt; ++t) {
        const glm::uvec3 tri = mesh.tris[t];
        if (tri.x >= nv || tri.y >= nv || tri.z >= nv || tri.x == tri.y ||
            tri.y == tri.z || tri.z == tri.x || mesh.tri_solid[t] >= mesh.solid_count ||
            mesh.tri_face[t] >= mesh.faces.size()) {
            if (diagnostic) *diagnostic = "cached triangle identity is invalid";
            return false;
        }
    }

    std::vector<std::uint8_t> seen(nt, 0);
    std::size_t member_count = 0;
    for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
        const EditMesh::Face& face = mesh.faces[f];
        if (face.tris.empty() || face.solid >= mesh.solid_count ||
            !finite_vec3(face.normal) || !finite_vec3(face.center)) {
            if (diagnostic) *diagnostic = "cached logical face is invalid";
            return false;
        }
        for (std::uint32_t t : face.tris) {
            if (t >= nt || seen[t] || mesh.tri_face[t] != f ||
                mesh.tri_solid[t] != face.solid) {
                if (diagnostic) *diagnostic = "cached logical face membership is invalid";
                return false;
            }
            seen[t] = 1;
            ++member_count;
        }
    }
    if (member_count != nt) {
        if (diagnostic) *diagnostic = "cached logical faces do not cover every triangle";
        return false;
    }

    for (const EditMesh::Edge& edge : mesh.edges) {
        if (edge.v0 >= nv || edge.v1 >= nv || edge.v0 >= edge.v1 ||
            edge.t0 >= nt || (edge.t1 != EditMesh::kNone && edge.t1 >= nt) ||
            !triangle_has_edge(mesh.tris[edge.t0], edge.v0, edge.v1) ||
            (edge.t1 != EditMesh::kNone &&
             !triangle_has_edge(mesh.tris[edge.t1], edge.v0, edge.v1))) {
            if (diagnostic) *diagnostic = "cached edge topology is invalid";
            return false;
        }
    }
    if (!finite_vec3(mesh.bmin) || !finite_vec3(mesh.bmax)) {
        if (diagnostic) *diagnostic = "cached bounds are non-finite";
        return false;
    }
    glm::vec3 bmin = mesh.pos.front(), bmax = mesh.pos.front();
    for (const glm::vec3& position : mesh.pos) {
        bmin = glm::min(bmin, position);
        bmax = glm::max(bmax, position);
    }
    if (bmin != mesh.bmin || bmax != mesh.bmax) {
        if (diagnostic) *diagnostic = "cached bounds do not match geometry";
        return false;
    }
    return true;
}

std::array<unsigned char, kCacheHeaderBytes> make_header(
    const Digest& source, const Digest& schema, const Digest& integrity,
    std::uint64_t source_size, std::uint64_t payload_size, const EditMesh& mesh) {
    std::array<unsigned char, kCacheHeaderBytes> header{};
    std::copy(kCacheMagic.begin(), kCacheMagic.end(), header.begin());
    put_u32(header.data() + 8, kCacheFormat);
    put_u32(header.data() + 12, kCacheHeaderBytes);
    std::copy(source.begin(), source.end(), header.begin() + 16);
    std::copy(schema.begin(), schema.end(), header.begin() + 48);
    std::copy(integrity.begin(), integrity.end(), header.begin() + 80);
    put_u64(header.data() + 112, source_size);
    put_u64(header.data() + 120, payload_size);
    put_u32(header.data() + 128, static_cast<std::uint32_t>(mesh.pos.size()));
    put_u32(header.data() + 132, static_cast<std::uint32_t>(mesh.tris.size()));
    put_u32(header.data() + 136, static_cast<std::uint32_t>(mesh.faces.size()));
    put_u32(header.data() + 140, static_cast<std::uint32_t>(mesh.edges.size()));
    put_u32(header.data() + 144, mesh.solid_count);
    return header;
}

bool write_mesh_cache(const std::filesystem::path& root,
                      const std::filesystem::path& path, const Digest& source,
                      const Digest& schema, std::uint64_t source_size,
                      const EditMesh& mesh, std::uint64_t expected_payload,
                      std::uint64_t* cache_bytes, std::string* diagnostic) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        if (diagnostic) *diagnostic = "cannot create mesh cache directory: " + ec.message();
        return false;
    }
    std::filesystem::create_directories(root / "tmp", ec);
    if (ec) {
        if (diagnostic) *diagnostic = "cannot create mesh cache temp directory: " + ec.message();
        return false;
    }
    const std::filesystem::path temporary = temporary_cache_object(root, path);
    Digest payload_digest{};
    std::uint64_t payload_size = 0;
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        std::array<unsigned char, kCacheHeaderBytes> blank{};
        output.write(reinterpret_cast<const char*>(blank.data()), blank.size());
        PayloadWriter writer(&output);
        bool ok = true;
        for (const glm::vec3& position : mesh.pos) ok = ok && writer.vec3(position);
        for (const glm::uvec3& tri : mesh.tris)
            ok = ok && writer.u32(tri.x) && writer.u32(tri.y) && writer.u32(tri.z);
        ok = ok && writer.bytes(mesh.tri_material.data(), mesh.tri_material.size());
        for (std::uint32_t id : mesh.tri_solid) ok = ok && writer.u32(id);
        for (std::uint32_t id : mesh.tri_face) ok = ok && writer.u32(id);
        for (const EditMesh::Face& face : mesh.faces) {
            ok = ok && writer.u32(static_cast<std::uint32_t>(face.tris.size()));
            for (std::uint32_t tri : face.tris) ok = ok && writer.u32(tri);
            ok = ok && writer.vec3(face.normal) && writer.vec3(face.center) &&
                 writer.u32(face.solid) && writer.u8(face.planar ? 1 : 0) &&
                 writer.u8(0) && writer.u8(0) && writer.u8(0);
        }
        for (const EditMesh::Edge& edge : mesh.edges) {
            ok = ok && writer.u32(edge.v0) && writer.u32(edge.v1) &&
                 writer.u32(edge.t0) && writer.u32(edge.t1) &&
                 writer.u8(edge.feature ? 1 : 0) && writer.u8(0) &&
                 writer.u8(0) && writer.u8(0);
        }
        ok = ok && writer.vec3(mesh.bmin) && writer.vec3(mesh.bmax);
        payload_size = writer.count();
        payload_digest = writer.finish();
        if (!ok || !writer.good() || payload_size != expected_payload) {
            output.close();
            std::filesystem::remove(temporary, ec);
            if (diagnostic) *diagnostic = "mesh cache serialization failed";
            return false;
        }
        const Digest integrity = entry_digest(
            source, schema, payload_digest, source_size, payload_size,
            static_cast<std::uint32_t>(mesh.pos.size()),
            static_cast<std::uint32_t>(mesh.tris.size()),
            static_cast<std::uint32_t>(mesh.faces.size()),
            static_cast<std::uint32_t>(mesh.edges.size()), mesh.solid_count);
        const auto header = make_header(source, schema, integrity, source_size,
                                        payload_size, mesh);
        output.seekp(0);
        output.write(reinterpret_cast<const char*>(header.data()), header.size());
        output.flush();
        if (!output) {
            output.close();
            std::filesystem::remove(temporary, ec);
            if (diagnostic) *diagnostic = "mesh cache write failed";
            return false;
        }
    }
    if (!atomically_publish(temporary, path, diagnostic)) return false;
    *cache_bytes = kCacheHeaderBytes + payload_size;
    return true;
}

bool read_mesh_cache(const std::filesystem::path& path, const Digest& source,
                     const Digest& schema, const StepCacheOptions& options,
                     EditMesh* out, std::uint64_t* cache_bytes,
                     std::string* diagnostic) {
    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(path, ec);
    if (ec || file_size < kCacheHeaderBytes || file_size > options.max_entry_bytes) {
        if (diagnostic) *diagnostic = ec ? "cannot stat mesh cache" : "mesh cache size is invalid";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    std::array<unsigned char, kCacheHeaderBytes> header{};
    input.read(reinterpret_cast<char*>(header.data()), header.size());
    if (!input || !std::equal(kCacheMagic.begin(), kCacheMagic.end(), header.begin()) ||
        get_u32(header.data() + 8) != kCacheFormat ||
        get_u32(header.data() + 12) != kCacheHeaderBytes ||
        !std::equal(source.begin(), source.end(), header.begin() + 16) ||
        !std::equal(schema.begin(), schema.end(), header.begin() + 48)) {
        if (diagnostic) *diagnostic = "mesh cache header does not match source/schema";
        return false;
    }

    Digest expected_integrity{};
    std::copy_n(header.begin() + 80, expected_integrity.size(), expected_integrity.begin());
    const std::uint64_t header_source_size = get_u64(header.data() + 112);
    const std::uint64_t payload_size = get_u64(header.data() + 120);
    const std::uint32_t nv = get_u32(header.data() + 128);
    const std::uint32_t nt = get_u32(header.data() + 132);
    const std::uint32_t nf = get_u32(header.data() + 136);
    const std::uint32_t ne = get_u32(header.data() + 140);
    const std::uint32_t sc = get_u32(header.data() + 144);
    if (payload_size != file_size - kCacheHeaderBytes || nv == 0 || nt == 0 ||
        nf == 0 || sc == 0 || nv > options.max_vertices ||
        nt > options.max_triangles || nf > options.max_faces ||
        ne > options.max_edges || sc > nt) {
        if (diagnostic) *diagnostic = "mesh cache counts exceed bounds";
        return false;
    }

    std::uint64_t minimum = 24;
    auto add_product = [&](std::uint64_t count, std::uint64_t size) {
        std::uint64_t product = 0;
        return checked_mul(count, size, &product) && checked_add(minimum, product, &minimum);
    };
    if (!add_product(nv, 12) || !add_product(nt, 12 + 1 + 4 + 4) ||
        !add_product(nf, 36) || !add_product(ne, 20) ||
        !add_product(nt, 4) || minimum > payload_size) {
        if (diagnostic) *diagnostic = "mesh cache payload is too small for its counts";
        return false;
    }

    EditMesh mesh;
    mesh.pos.resize(nv);
    mesh.tris.resize(nt);
    mesh.tri_material.resize(nt);
    mesh.tri_solid.resize(nt);
    mesh.tri_face.resize(nt);
    mesh.faces.resize(nf);
    mesh.edges.resize(ne);
    mesh.solid_count = sc;
    PayloadReader reader(&input, payload_size);
    bool ok = true;
    for (glm::vec3& position : mesh.pos) ok = ok && reader.vec3(&position);
    for (glm::uvec3& tri : mesh.tris)
        ok = ok && reader.u32(&tri.x) && reader.u32(&tri.y) && reader.u32(&tri.z);
    ok = ok && reader.bytes(mesh.tri_material.data(), mesh.tri_material.size());
    for (std::uint32_t& id : mesh.tri_solid) ok = ok && reader.u32(&id);
    for (std::uint32_t& id : mesh.tri_face) ok = ok && reader.u32(&id);
    std::uint64_t face_members = 0;
    for (EditMesh::Face& face : mesh.faces) {
        std::uint32_t count = 0;
        ok = ok && reader.u32(&count);
        if (!ok || count > nt || face_members > nt - count) {
            ok = false;
            break;
        }
        face_members += count;
        face.tris.resize(count);
        for (std::uint32_t& tri : face.tris) ok = ok && reader.u32(&tri);
        std::uint8_t planar = 0, reserved[3]{};
        ok = ok && reader.vec3(&face.normal) && reader.vec3(&face.center) &&
             reader.u32(&face.solid) && reader.u8(&planar) &&
             reader.u8(&reserved[0]) && reader.u8(&reserved[1]) &&
             reader.u8(&reserved[2]);
        if (planar > 1 || reserved[0] || reserved[1] || reserved[2]) ok = false;
        face.planar = planar != 0;
    }
    for (EditMesh::Edge& edge : mesh.edges) {
        std::uint8_t feature = 0, reserved[3]{};
        ok = ok && reader.u32(&edge.v0) && reader.u32(&edge.v1) &&
             reader.u32(&edge.t0) && reader.u32(&edge.t1) &&
             reader.u8(&feature) && reader.u8(&reserved[0]) &&
             reader.u8(&reserved[1]) && reader.u8(&reserved[2]);
        if (feature > 1 || reserved[0] || reserved[1] || reserved[2]) ok = false;
        edge.feature = feature != 0;
    }
    ok = ok && reader.vec3(&mesh.bmin) && reader.vec3(&mesh.bmax);
    const Digest actual_payload = reader.finish();
    const Digest actual_integrity = entry_digest(
        source, schema, actual_payload, header_source_size, payload_size,
        nv, nt, nf, ne, sc);
    if (!ok || reader.remaining() != 0 || face_members != nt ||
        actual_integrity != expected_integrity) {
        if (diagnostic) *diagnostic = "mesh cache payload is truncated or corrupt";
        return false;
    }
    if (!validate_cached_mesh(mesh, diagnostic)) return false;
    *cache_bytes = file_size;
    *out = std::move(mesh);
    return true;
}

enum class TempOwner { Live, Dead, Unknown };

TempOwner temporary_owner(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    const std::size_t marker = name.rfind(".tmp.");
    if (marker == std::string::npos) return TempOwner::Unknown;
    const std::size_t begin = marker + 5;
    const std::size_t end = name.find('.', begin);
    if (begin == end || end == std::string::npos) return TempOwner::Unknown;
    std::uint64_t pid = 0;
    for (std::size_t i = begin; i < end; ++i) {
        if (name[i] < '0' || name[i] > '9' ||
            pid > (std::numeric_limits<std::uint64_t>::max() - 9) / 10)
            return TempOwner::Unknown;
        pid = pid * 10 + static_cast<unsigned>(name[i] - '0');
    }
    if (pid == 0 || pid > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
        return TempOwner::Unknown;
#if defined(__unix__) || defined(__APPLE__)
    errno = 0;
    if (::kill(static_cast<int>(pid), 0) == 0 || errno == EPERM)
        return TempOwner::Live;
    if (errno == ESRCH) return TempOwner::Dead;
#endif
    return TempOwner::Unknown;
}

std::uint64_t sweep_temporary_cache(const std::filesystem::path& root,
                                    std::uint64_t max_bytes,
                                    std::string* diagnostic) {
    const std::filesystem::path temporary_root = root / "tmp";
    std::error_code ec;
    if (!std::filesystem::exists(temporary_root, ec) || ec) return 0;
    std::uint64_t total = 0;
    std::filesystem::directory_iterator it(
        temporary_root, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || ec) {
            ec.clear();
            continue;
        }
        const std::uint64_t size = it->file_size(ec);
        if (ec) { ec.clear(); continue; }
        const auto modified = it->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        const TempOwner owner = temporary_owner(it->path());
        const bool old_unknown =
            owner == TempOwner::Unknown &&
            modified < std::filesystem::file_time_type::clock::now() -
                           std::chrono::hours(24);
        if (owner == TempOwner::Dead || old_unknown) {
            const bool removed = std::filesystem::remove(it->path(), ec);
            if (!ec || removed) {
                ec.clear();
                continue;
            }
            ec.clear();
        }
        total = total > std::numeric_limits<std::uint64_t>::max() - size
                    ? std::numeric_limits<std::uint64_t>::max()
                    : total + size;
    }
    if (max_bytes != 0 && total > max_bytes)
        append_diagnostic(diagnostic,
                          "live or locked cache temporaries exceed retention bound");
    return total;
}

void prune_cache(const std::filesystem::path& root, std::uint64_t max_bytes,
                 const std::filesystem::path& keep, std::string* diagnostic) {
    struct Entry {
        std::filesystem::path path;
        std::uint64_t size;
        std::filesystem::file_time_type modified;
        bool evictable = true;
    };
    std::vector<Entry> entries;
    std::uint64_t total = sweep_temporary_cache(root, max_bytes, diagnostic);
    std::error_code ec;
    const std::filesystem::path objects = root / "objects";
    if (!std::filesystem::exists(objects, ec) || ec) return;
    std::filesystem::recursive_directory_iterator it(
        objects, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || ec) {
            ec.clear();
            continue;
        }
        if (it->path().extension() != ".cstepmesh") continue;
        const std::uint64_t size = it->file_size(ec);
        if (ec) { ec.clear(); continue; }
        const auto modified = it->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        total = total > std::numeric_limits<std::uint64_t>::max() - size
                    ? std::numeric_limits<std::uint64_t>::max()
                    : total + size;
        entries.push_back({it->path(), size, modified, true});
    }
    if (max_bytes == 0 || total <= max_bytes) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.modified != b.modified) return a.modified < b.modified;
        return a.path.string() < b.path.string();
    });
    for (const Entry& entry : entries) {
        if (total <= max_bytes) break;
        if (!entry.evictable || entry.path == keep) continue;
        std::filesystem::remove(entry.path, ec);
        if (!ec) total = total >= entry.size ? total - entry.size : 0;
        else ec.clear();
    }
    if (total > max_bytes)
        append_diagnostic(diagnostic, "cache retention bound could not evict locked entries");
}

} // namespace

std::filesystem::path default_step_cache_root() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"))
        if (*xdg) return std::filesystem::path(xdg) / "carbon/step-mesh";
    if (const char* home = std::getenv("HOME"))
        if (*home) return std::filesystem::path(home) / ".cache/carbon/step-mesh";
    return std::filesystem::temp_directory_path() / "carbon/step-mesh";
}

static bool load_step_cached_attempt(const std::string& path, EditMesh* out,
                                     std::string* err, StepCacheReport* report,
                                     const StepCacheOptions& options,
                                     const StepLoadFunction& loader,
                                     bool* retry_source) {
    if (err) err->clear();
    if (report) *report = {};
    *retry_source = false;
    if (!out) {
        if (err) *err = "STEP cache output pointer is null";
        return false;
    }
    *out = {};
    if (!loader) {
        if (err) *err = "STEP cache loader callback is empty";
        return false;
    }

    StepCacheReport local;
    const std::filesystem::path source(path);
    const std::filesystem::path root = options.root.empty()
                                           ? default_step_cache_root()
                                           : options.root;
    // A killed import may leave a large same-directory atomic-write temp.
    // Sweep dead writers and count live/young temps before probing any hit, so
    // repeated cancellations cannot bypass the retention ceiling.
    sweep_temporary_cache(root, options.max_cache_bytes,
                          &local.cache_diagnostic);
    Digest source_hash{};
    SourceStamp stamp;
    bool stamp_valid = false;
    bool fingerprint_changed = false;
    std::string fingerprint_diagnostic;
    const auto fingerprint_start = Clock::now();
    bool have_fingerprint = source_digest(
        source, root, &source_hash, &stamp, &stamp_valid,
        &local.source_hash_reused, &fingerprint_changed,
        &fingerprint_diagnostic);
    local.fingerprint_ms = elapsed_ms(fingerprint_start);
    local.source_bytes = stamp.size;
    append_diagnostic(&local.cache_diagnostic, fingerprint_diagnostic);
    if (fingerprint_changed) {
        *retry_source = true;
        if (report) *report = local;
        return false;
    }

    Digest schema_hash{};
    if (have_fingerprint) {
        schema_hash = schema_digest(options);
        local.cache_path = cache_object_path(root, cache_key(source_hash, schema_hash));
        std::error_code ec;
        if (std::filesystem::is_regular_file(local.cache_path, ec) && !ec) {
            std::string cache_error;
            const auto read_start = Clock::now();
            if (read_mesh_cache(local.cache_path, source_hash, schema_hash, options,
                                out, &local.cache_bytes, &cache_error)) {
                local.cache_read_ms = elapsed_ms(read_start);
                if (!source_matches_stamp(source, stamp,
                                          &local.cache_diagnostic)) {
                    *out = {};
                    *retry_source = true;
                    if (report) *report = local;
                    return false;
                }
                local.disposition = StepCacheDisposition::Hit;
                std::filesystem::last_write_time(
                    local.cache_path, std::filesystem::file_time_type::clock::now(), ec);
                if (report) *report = local;
                return true;
            }
            local.cache_read_ms = elapsed_ms(read_start);
            append_diagnostic(&local.cache_diagnostic, cache_error);
            std::filesystem::remove(local.cache_path, ec); // disposable corruption only
        }
    }

    const auto loader_start = Clock::now();
    const bool loader_ok = loader(path, out, err);
    local.loader_ms = elapsed_ms(loader_start);
    if (stamp_valid &&
        !source_matches_stamp(source, stamp, &local.cache_diagnostic)) {
        *out = {};
        if (err) err->clear();
        *retry_source = true;
        if (report) *report = local;
        return false;
    }
    if (!loader_ok) {
        if (report) *report = local;
        return false;
    }
    if (out->empty()) {
        if (err) *err = "STEP loader returned empty geometry";
        if (report) *report = local;
        return false;
    }

    if (have_fingerprint) {
        const auto verification_start = Clock::now();
        const ContentCheck content = source_matches_content(
            source, stamp, source_hash, &local.cache_diagnostic);
        local.fingerprint_ms += elapsed_ms(verification_start);
        if (content == ContentCheck::Changed) {
            *out = {};
            if (err) err->clear();
            *retry_source = true;
            if (report) *report = local;
            return false;
        }
        if (content == ContentCheck::Unavailable) have_fingerprint = false;
    }

    std::string mesh_error;
    std::uint64_t payload_bytes = 0;
    if (!have_fingerprint || !validate_cached_mesh(*out, &mesh_error) ||
        !serialized_payload_size(*out, &payload_bytes)) {
        local.disposition = StepCacheDisposition::MissNotStored;
        append_diagnostic(&local.cache_diagnostic,
                          have_fingerprint ? (mesh_error.empty()
                                                  ? "mesh cache size overflow"
                                                  : mesh_error)
                                           : "source fingerprint unavailable; import was not cached");
        if (stamp_valid &&
            !source_matches_stamp(source, stamp, &local.cache_diagnostic)) {
            *out = {};
            *retry_source = true;
            if (report) *report = local;
            return false;
        }
        if (report) *report = local;
        return true;
    }
    const std::uint64_t entry_bytes = payload_bytes + kCacheHeaderBytes;
    if (entry_bytes > options.max_entry_bytes ||
        (options.max_cache_bytes != 0 && entry_bytes > options.max_cache_bytes) ||
        out->pos.size() > options.max_vertices ||
        out->tris.size() > options.max_triangles ||
        out->faces.size() > options.max_faces ||
        out->edges.size() > options.max_edges) {
        local.disposition = StepCacheDisposition::MissNotStored;
        append_diagnostic(&local.cache_diagnostic,
                          "derived mesh exceeds configured cache bounds");
        if (stamp_valid &&
            !source_matches_stamp(source, stamp, &local.cache_diagnostic)) {
            *out = {};
            *retry_source = true;
            if (report) *report = local;
            return false;
        }
        if (report) *report = local;
        return true;
    }

    const auto write_start = Clock::now();
    std::string write_error;
    if (write_mesh_cache(root, local.cache_path, source_hash, schema_hash, stamp.size,
                         *out, payload_bytes, &local.cache_bytes, &write_error)) {
        local.disposition = StepCacheDisposition::MissStored;
        prune_cache(root, options.max_cache_bytes, local.cache_path,
                    &local.cache_diagnostic);
    } else {
        local.disposition = StepCacheDisposition::MissNotStored;
        append_diagnostic(&local.cache_diagnostic, write_error);
    }
    local.cache_write_ms = elapsed_ms(write_start);
    if (stamp_valid &&
        !source_matches_stamp(source, stamp, &local.cache_diagnostic)) {
        if (local.disposition == StepCacheDisposition::MissStored) {
            std::error_code remove_error;
            std::filesystem::remove(local.cache_path, remove_error);
        }
        *out = {};
        if (err) err->clear();
        *retry_source = true;
        if (report) *report = local;
        return false;
    }
    if (report) *report = local;
    return true;
}

void merge_step_cache_report(StepCacheReport* aggregate,
                             const StepCacheReport& attempt,
                             bool first) {
    if (first) {
        *aggregate = attempt;
        return;
    }
    const double fingerprint_ms = aggregate->fingerprint_ms + attempt.fingerprint_ms;
    const double cache_read_ms = aggregate->cache_read_ms + attempt.cache_read_ms;
    const double loader_ms = aggregate->loader_ms + attempt.loader_ms;
    const double cache_write_ms = aggregate->cache_write_ms + attempt.cache_write_ms;
    const std::string prior_diagnostic = aggregate->cache_diagnostic;
    *aggregate = attempt;
    aggregate->fingerprint_ms = fingerprint_ms;
    aggregate->cache_read_ms = cache_read_ms;
    aggregate->loader_ms = loader_ms;
    aggregate->cache_write_ms = cache_write_ms;
    aggregate->cache_diagnostic = prior_diagnostic;
    append_diagnostic(&aggregate->cache_diagnostic, attempt.cache_diagnostic);
}

bool load_step_cached_with(const std::string& path, EditMesh* out,
                           std::string* err, StepCacheReport* report,
                           const StepCacheOptions& options,
                           const StepLoadFunction& loader) {
    constexpr unsigned kMaxSourceStabilityAttempts = 3;
    StepCacheReport aggregate;
    for (unsigned attempt = 0; attempt < kMaxSourceStabilityAttempts; ++attempt) {
        StepCacheReport current;
        bool retry_source = false;
        const bool ok = load_step_cached_attempt(
            path, out, err, &current, options, loader, &retry_source);
        merge_step_cache_report(&aggregate, current, attempt == 0);
        if (!retry_source) {
            if (report) *report = aggregate;
            return ok;
        }
        append_diagnostic(&aggregate.cache_diagnostic,
                          "retrying after concurrent source mutation");
    }
    if (out) *out = {};
    if (err)
        *err = "STEP source kept changing during import; retry after the writer finishes";
    append_diagnostic(&aggregate.cache_diagnostic,
                      "source stability retry limit reached");
    if (report) *report = aggregate;
    return false;
}

bool load_step_cached(const std::string& path, EditMesh* out, std::string* err,
                      StepCacheReport* report,
                      const StepCacheOptions& options) {
    StepCacheReport local;
    StepCacheReport* used_report = report ? report : &local;
    const bool ok = load_step_cached_with(path, out, err, used_report, options,
                                          [](const std::string& source,
                                             EditMesh* mesh, std::string* error) {
                                              return load_step(source, mesh, error);
                                          });
    if (ok) {
        const char* state = used_report->disposition == StepCacheDisposition::Hit
                                ? "HIT"
                            : used_report->disposition == StepCacheDisposition::MissStored
                                ? "MISS/STORED"
                                : "MISS/UNCACHED";
        std::printf("[carbon] STEP cache %s: %.1f ms fingerprint, %.1f ms read, "
                    "%.1f ms loader, %.1f ms write (%zu verts, %zu tris)\n",
                    state, used_report->fingerprint_ms, used_report->cache_read_ms,
                    used_report->loader_ms, used_report->cache_write_ms,
                    out ? out->pos.size() : 0, out ? out->tris.size() : 0);
        if (!used_report->cache_diagnostic.empty())
            std::fprintf(stderr, "[carbon] STEP cache note: %s\n",
                         used_report->cache_diagnostic.c_str());
    }
    return ok;
}

} // namespace photon
