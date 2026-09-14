#include "procurement.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace photon::rechner {

namespace {

void set_error(std::string* error, const std::string& message) {
    if (error) *error = message;
}

std::string trim(std::string value) {
    const auto non_space = [](unsigned char c) { return !std::isspace(c); };
    const auto first = std::find_if(value.begin(), value.end(), non_space);
    const auto last = std::find_if(value.rbegin(), value.rend(), non_space).base();
    return first < last ? std::string(first, last) : std::string{};
}

std::string ascii_upper(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return value;
}

std::string ascii_lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

bool starts_with(const std::string& value, const std::string_view prefix) {
    return value.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), value.begin());
}

bool valid_https_url(const std::string& value) {
    if (!starts_with(ascii_lower(value), "https://")) return false;
    return std::none_of(value.begin(), value.end(), [](unsigned char c) {
        return std::iscntrl(c) || std::isspace(c);
    });
}

bool valid_url_field(const std::string& value, const char* label, std::string* error) {
    if (value.empty() || valid_https_url(value)) return true;
    set_error(error, std::string(label) + " must be empty or an HTTPS URL");
    return false;
}

bool valid_sha256(const std::string& value) {
    return value.size() == 64 &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) {
               return std::isdigit(c) || (c >= 'a' && c <= 'f');
           });
}

std::string canonical_asin(const std::string& raw) {
    const std::string value = ascii_upper(trim(raw));
    if (value.size() != 10) return {};
    if (!std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isalnum(c);
        }))
        return {};
    return value;
}

std::string canonical_mcmaster_number(const std::string& raw) {
    const std::string value = ascii_upper(trim(raw));
    if (value.size() < 3 || value.size() > 32) return {};
    if (!std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isalnum(c) || c == '-';
        }))
        return {};
    return value;
}

struct FormatInfo {
    const char* format;
    const char* extension;
    bool exact_capable;
};

std::optional<FormatInfo> format_info(const std::filesystem::path& path) {
    const std::string extension = ascii_lower(path.extension().string());
    if (extension == ".step" || extension == ".stp")
        return FormatInfo{"step", ".step", true};
    if (extension == ".iges" || extension == ".igs")
        return FormatInfo{"iges", ".iges", true};
    if (extension == ".stl") return FormatInfo{"stl", ".stl", false};
    if (extension == ".obj") return FormatInfo{"obj", ".obj", false};
    if (extension == ".ply") return FormatInfo{"ply", ".ply", false};
    if (extension == ".fbx") return FormatInfo{"fbx", ".fbx", false};
    if (extension == ".3dm") return FormatInfo{"3dm", ".3dm", false};
    return std::nullopt;
}

class Sha256 {
public:
    void update(const unsigned char* bytes, std::size_t count) {
        total_bytes_ += count;
        while (count > 0) {
            const std::size_t copied = std::min(count, block_.size() - used_);
            std::copy_n(bytes, copied, block_.begin() + static_cast<std::ptrdiff_t>(used_));
            bytes += copied;
            count -= copied;
            used_ += copied;
            if (used_ == block_.size()) {
                transform(block_.data());
                used_ = 0;
            }
        }
    }

    std::string finish() {
        const std::uint64_t bit_count = total_bytes_ * 8;
        block_[used_++] = 0x80;
        if (used_ > 56) {
            std::fill(block_.begin() + static_cast<std::ptrdiff_t>(used_), block_.end(), 0);
            transform(block_.data());
            used_ = 0;
        }
        std::fill(block_.begin() + static_cast<std::ptrdiff_t>(used_), block_.begin() + 56, 0);
        for (unsigned i = 0; i < 8; ++i)
            block_[63 - i] = static_cast<unsigned char>(bit_count >> (i * 8));
        transform(block_.data());

        std::ostringstream out;
        out << std::hex << std::setfill('0');
        for (std::uint32_t value : state_) out << std::setw(8) << value;
        return out.str();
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

bool has_step_header(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::array<char, 4096> prefix{};
    input.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    const std::string_view text(prefix.data(), static_cast<std::size_t>(input.gcount()));
    return text.find("ISO-10303-21") != std::string_view::npos;
}

bool validate_registered_asset(const RegisteredLocalAsset& asset,
                               std::string* error) {
    if (asset.geometry.uri.empty() || asset.geometry.format.empty() ||
        !valid_sha256(asset.geometry.sha256)) {
        set_error(error, "attached geometry is not a complete registered local asset");
        return false;
    }
    if (asset.provenance.empty() || asset.recorded_at_utc.empty()) {
        set_error(error, "attached geometry requires provenance and a recorded timestamp");
        return false;
    }
    return true;
}

bool add_attribute(std::vector<Attribute>* attributes, Attribute value,
                   std::string* error) {
    if (value.key.empty()) {
        set_error(error, "component specification keys must not be empty");
        return false;
    }
    if (value.has_number && !std::isfinite(value.number)) {
        set_error(error, "numeric component specifications must be finite");
        return false;
    }
    const auto duplicate = std::find_if(attributes->begin(), attributes->end(),
                                        [&](const Attribute& existing) {
                                            return existing.key == value.key;
                                        });
    if (duplicate != attributes->end()) {
        set_error(error, "duplicate component specification key: " + value.key);
        return false;
    }
    attributes->push_back(std::move(value));
    return true;
}

bool add_text(std::vector<Attribute>* attributes, const std::string& key,
              const std::string& label, const std::string& text,
              std::string* error) {
    if (text.empty()) return true;
    Attribute value;
    value.key = key;
    value.label = label;
    value.text = text;
    return add_attribute(attributes, std::move(value), error);
}

bool add_number(std::vector<Attribute>* attributes, const std::string& key,
                const std::string& label, double number, const std::string& unit,
                const std::string& source_text, std::string* error) {
    Attribute value;
    value.key = key;
    value.label = label;
    value.text = source_text;
    value.number = number;
    value.unit = unit;
    value.has_number = true;
    return add_attribute(attributes, std::move(value), error);
}

void add_tag(std::vector<std::string>* tags, const std::string& value) {
    if (value.empty() || std::find(tags->begin(), tags->end(), value) != tags->end()) return;
    tags->push_back(value);
}

bool copy_specifications(const std::vector<Attribute>& source,
                         std::vector<Attribute>* target,
                         std::string* error) {
    for (const Attribute& attribute : source)
        if (!add_attribute(target, attribute, error)) return false;
    return true;
}

bool append_offers(const std::vector<ObservedOffer>& offers,
                   const std::string& supplier, const std::string& sku,
                   const std::string& product_url,
                   ComponentDefinition* definition, std::string* error) {
    for (std::size_t i = 0; i < offers.size(); ++i) {
        const ObservedOffer& offer = offers[i];
        if (!std::isfinite(offer.price) || offer.price < 0.0 ||
            !std::isfinite(offer.minimum_purchase_quantity) ||
            offer.minimum_purchase_quantity <= 0.0) {
            set_error(error, "offer price and minimum purchase quantity must be valid");
            return false;
        }
        if (offer.currency.empty() || offer.observed_at_utc.empty()) {
            set_error(error, "every offer requires currency and observed_at_utc");
            return false;
        }
        if (!valid_url_field(offer.source_url, "offer source", error)) return false;

        PriceSnapshot snapshot;
        snapshot.supplier = supplier;
        snapshot.sku = sku;
        snapshot.unit_price = offer.price;
        snapshot.currency = ascii_upper(trim(offer.currency));
        snapshot.minimum_quantity = offer.minimum_purchase_quantity;
        snapshot.availability = offer.availability;
        snapshot.captured_at_utc = offer.observed_at_utc;
        snapshot.source_url = offer.source_url.empty() ? product_url : offer.source_url;
        definition->prices.push_back(std::move(snapshot));

        const std::string prefix = "procurement.offer." + std::to_string(i) + ".";
        if (!add_text(&definition->attributes, prefix + "seller", "Observed seller",
                      offer.seller, error) ||
            !add_text(&definition->attributes, prefix + "region", "Observed region",
                      offer.region, error))
            return false;
    }
    return true;
}

std::string dimension_source_text(double value, LengthUnit unit) {
    std::ostringstream out;
    out << std::setprecision(12) << value
        << (unit == LengthUnit::Inch ? " in" : " mm");
    return out.str();
}

} // namespace

bool file_sha256(const std::filesystem::path& path, std::string* digest,
                 std::string* error) {
    if (digest) digest->clear();
    if (error) error->clear();
    if (!digest) {
        set_error(error, "file_sha256 output pointer is null");
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        set_error(error, "cannot read local asset: " + path.string());
        return false;
    }
    Sha256 hash;
    std::array<unsigned char, 1024 * 1024> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()),
                   static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count > 0) hash.update(buffer.data(), static_cast<std::size_t>(count));
    }
    if (!input.eof()) {
        set_error(error, "failed while hashing local asset: " + path.string());
        return false;
    }
    *digest = hash.finish();
    return true;
}

bool register_local_asset(const std::filesystem::path& source,
                          const std::filesystem::path& cache_root,
                          const LocalAssetOptions& options,
                          RegisteredLocalAsset* out,
                          std::string* error) {
    if (out) *out = {};
    if (error) error->clear();
    if (!out) {
        set_error(error, "registered asset output pointer is null");
        return false;
    }
    if (options.provenance.empty() || options.recorded_at_utc.empty()) {
        set_error(error, "local asset registration requires provenance and recorded_at_utc");
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec) || ec) {
        set_error(error, "selected local asset is not a regular file: " + source.string());
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(source, ec);
    if (ec || size == 0) {
        set_error(error, "selected local asset is empty or unreadable: " + source.string());
        return false;
    }
    const std::optional<FormatInfo> format = format_info(source);
    if (!format) {
        set_error(error, "unsupported attached geometry format: " + source.extension().string());
        return false;
    }
    if (options.exact_cad && !format->exact_capable) {
        set_error(error, "mesh/proxy formats cannot be registered as exact CAD");
        return false;
    }

    std::string digest;
    if (!file_sha256(source, &digest, error)) return false;
    const std::filesystem::path destination =
        cache_root / "sha256" / digest.substr(0, 2) /
        (digest + std::string(format->extension));
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        set_error(error, "cannot create local asset cache: " + ec.message());
        return false;
    }

    if (std::filesystem::exists(destination, ec) && !ec) {
        std::string existing_digest;
        if (!file_sha256(destination, &existing_digest, error)) return false;
        if (existing_digest != digest) {
            set_error(error, "content-addressed cache checksum mismatch: " +
                                 destination.string());
            return false;
        }
    } else {
        static std::atomic<unsigned long long> sequence{0};
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        std::filesystem::path temporary = destination;
        temporary += ".tmp-" + std::to_string(ticks) + "-" +
                     std::to_string(sequence.fetch_add(1));
        if (!std::filesystem::copy_file(source, temporary,
                                        std::filesystem::copy_options::none, ec)) {
            set_error(error, "cannot copy selected asset into cache: " + ec.message());
            return false;
        }
        std::string copied_digest;
        if (!file_sha256(temporary, &copied_digest, error) || copied_digest != digest) {
            std::filesystem::remove(temporary, ec);
            if (error && error->empty())
                *error = "copied local asset failed checksum verification";
            return false;
        }
        std::filesystem::rename(temporary, destination, ec);
        if (ec) {
            std::string existing_digest;
            if (!std::filesystem::exists(destination) ||
                !file_sha256(destination, &existing_digest, error) ||
                existing_digest != digest) {
                std::filesystem::remove(temporary, ec);
                set_error(error, "cannot finalize local asset cache entry");
                return false;
            }
            std::filesystem::remove(temporary, ec);
        }
    }

    out->source_path = std::filesystem::absolute(source).lexically_normal();
    out->materialized_path = std::filesystem::absolute(destination).lexically_normal();
    out->provenance = options.provenance;
    out->recorded_at_utc = options.recorded_at_utc;
    out->geometry.uri = out->materialized_path.generic_string();
    out->geometry.format = format->format;
    out->geometry.sha256 = digest;
    out->geometry.exact_cad = options.exact_cad;
    return true;
}

bool register_mcmaster_step(const std::filesystem::path& downloaded_step,
                            const std::filesystem::path& cache_root,
                            const std::string& provenance,
                            const std::string& recorded_at_utc,
                            RegisteredLocalAsset* out,
                            std::string* error) {
    if (out) *out = {};
    if (error) error->clear();
    if (!out) {
        set_error(error, "registered McMaster STEP output pointer is null");
        return false;
    }
    const std::optional<FormatInfo> format = format_info(downloaded_step);
    if (!format || std::string_view(format->format) != "step") {
        set_error(error, "McMaster CAD registration accepts one user-downloaded STEP file");
        return false;
    }
    if (!has_step_header(downloaded_step)) {
        set_error(error, "selected McMaster file does not contain a STEP ISO-10303-21 header");
        return false;
    }
    return register_local_asset(downloaded_step, cache_root,
                                LocalAssetOptions{true, provenance, recorded_at_utc},
                                out, error);
}

std::string amazon_asin_from_url(const std::string& url) {
    const std::string lowered = ascii_lower(url);
    static constexpr std::array<std::string_view, 4> markers{
        "/gp/product/", "/gp/aw/d/", "/dp/", "asin=",
    };
    for (const std::string_view marker : markers) {
        const std::size_t found = lowered.find(marker);
        if (found == std::string::npos) continue;
        const std::size_t start = found + marker.size();
        if (start + 10 > url.size()) continue;
        const std::string candidate = canonical_asin(url.substr(start, 10));
        if (candidate.empty()) continue;
        if (start + 10 < url.size() &&
            std::isalnum(static_cast<unsigned char>(url[start + 10])))
            continue;
        return candidate;
    }
    return {};
}

std::string normalize_thread_designation(const std::string& value) {
    std::string collapsed;
    bool pending_space = false;
    for (unsigned char c : trim(value)) {
        if (std::isspace(c)) {
            pending_space = !collapsed.empty();
            continue;
        }
        if (pending_space && c != 'x' && c != 'X' && c != '-') collapsed.push_back(' ');
        pending_space = false;
        collapsed.push_back(static_cast<char>(std::toupper(c)));
    }
    if (!collapsed.empty() && collapsed[0] == 'M') {
        collapsed.erase(std::remove(collapsed.begin(), collapsed.end(), ' '), collapsed.end());
        std::replace(collapsed.begin(), collapsed.end(), 'X', 'x');
    }
    return collapsed;
}

double to_millimeters(double value, LengthUnit unit) {
    return unit == LengthUnit::Inch ? value * 25.4 : value;
}

bool make_amazon_definition(const AmazonPartInput& input,
                            ComponentDefinition* out,
                            std::string* error) {
    if (out) *out = {};
    if (error) error->clear();
    if (!out) {
        set_error(error, "Amazon definition output pointer is null");
        return false;
    }
    const std::string explicit_asin = input.asin.empty() ? std::string{} :
                                      canonical_asin(input.asin);
    if (!input.asin.empty() && explicit_asin.empty()) {
        set_error(error, "Amazon ASIN must contain exactly ten letters or digits");
        return false;
    }
    const std::string url_asin = amazon_asin_from_url(input.product_url);
    if (!explicit_asin.empty() && !url_asin.empty() && explicit_asin != url_asin) {
        set_error(error, "Amazon URL ASIN does not match the user-entered ASIN");
        return false;
    }
    const std::string asin = explicit_asin.empty() ? url_asin : explicit_asin;
    if (asin.empty()) {
        set_error(error, "Amazon record requires an ASIN or a product URL containing one");
        return false;
    }
    if (input.title.empty() || input.pack_quantity == 0) {
        set_error(error, "Amazon record requires a title and positive pack quantity");
        return false;
    }
    if (!valid_url_field(input.product_url, "Amazon product URL", error) ||
        !valid_url_field(input.image_url, "Amazon image URL", error))
        return false;

    ComponentDefinition definition;
    definition.key = "amazon:" + asin;
    definition.name = input.title;
    definition.kind = input.kind;
    definition.category_path = input.category_path.empty()
                                   ? std::vector<std::string>{"suppliers", "amazon"}
                                   : input.category_path;
    definition.tags = input.tags;
    add_tag(&definition.tags, "amazon");
    add_tag(&definition.tags, "user-curated");
    definition.supplier_part.supplier = "amazon";
    definition.supplier_part.sku = asin;
    definition.supplier_part.manufacturer = input.manufacturer;
    definition.supplier_part.manufacturer_part_no = input.manufacturer_part_no;
    definition.supplier_part.product_url = input.product_url;
    definition.supplier_part.catalog_revision = "carbon.user-procurement/v1";
    definition.supplier_part.provenance =
        "user-entered Amazon record; no automated retrieval";
    definition.supplier_part.last_verified_utc = input.identity_recorded_at_utc;
    definition.supplier_part.verified = input.identity_user_confirmed;
    definition.purchase_unit = input.pack_quantity > 1 ? PurchaseUnit::Set
                                                       : PurchaseUnit::Each;
    definition.purchasable = true;
    if (!copy_specifications(input.specifications, &definition.attributes, error) ||
        !add_text(&definition.attributes, "amazon.asin", "Amazon ASIN", asin, error) ||
        !add_text(&definition.attributes, "amazon.selected_variant", "Selected variant",
                  input.selected_variant, error) ||
        !add_number(&definition.attributes, "amazon.pack_quantity", "Pack quantity",
                    static_cast<double>(input.pack_quantity), "items/pack", {}, error) ||
        !add_text(&definition.attributes, "amazon.image_url", "Recorded image URL",
                  input.image_url, error))
        return false;

    if (input.attached_geometry) {
        if (!validate_registered_asset(*input.attached_geometry, error)) return false;
        definition.geometry = input.attached_geometry->geometry;
        if (!add_text(&definition.attributes, "asset.provenance", "Geometry provenance",
                      input.attached_geometry->provenance, error) ||
            !add_text(&definition.attributes, "asset.recorded_at_utc", "Geometry recorded",
                      input.attached_geometry->recorded_at_utc, error))
            return false;
    }
    if (!append_offers(input.offers, "amazon", asin, input.product_url,
                       &definition, error))
        return false;
    *out = std::move(definition);
    return true;
}

bool make_mcmaster_definition(const McMasterPartInput& input,
                              ComponentDefinition* out,
                              std::string* error) {
    if (out) *out = {};
    if (error) error->clear();
    if (!out) {
        set_error(error, "McMaster definition output pointer is null");
        return false;
    }
    const std::string part_number = canonical_mcmaster_number(input.part_number);
    if (part_number.empty() || input.title.empty()) {
        set_error(error, "McMaster record requires a valid part number and title");
        return false;
    }
    if (!valid_url_field(input.product_url, "McMaster product URL", error) ||
        !valid_url_field(input.cad_download_url, "McMaster CAD URL", error))
        return false;

    ComponentDefinition definition;
    definition.key = "mcmaster:" + part_number;
    definition.name = input.title;
    definition.kind = input.fastener ? ComponentKind::Fastener : input.kind;
    definition.category_path = input.category_path.empty()
                                   ? std::vector<std::string>{
                                         "suppliers", "mcmaster",
                                         input.fastener ? "fasteners" : "purchased"}
                                   : input.category_path;
    definition.tags = input.tags;
    add_tag(&definition.tags, "mcmaster");
    add_tag(&definition.tags, "user-selected");
    definition.supplier_part.supplier = "mcmaster";
    definition.supplier_part.sku = part_number;
    definition.supplier_part.manufacturer = input.manufacturer;
    definition.supplier_part.manufacturer_part_no = input.manufacturer_part_no;
    definition.supplier_part.product_url = input.product_url;
    definition.supplier_part.cad_url = input.cad_download_url;
    definition.supplier_part.catalog_revision = "carbon.user-procurement/v1";
    definition.supplier_part.provenance =
        "user-selected McMaster-Carr record; no automated retrieval";
    definition.supplier_part.last_verified_utc = input.identity_recorded_at_utc;
    definition.supplier_part.verified = input.identity_user_confirmed;
    definition.purchase_unit = input.purchase_unit;
    definition.purchasable = true;
    if (!copy_specifications(input.specifications, &definition.attributes, error) ||
        !add_text(&definition.attributes, "mcmaster.part_number", "McMaster part number",
                  part_number, error))
        return false;

    if (input.fastener) {
        const FastenerMetadataInput& fastener = *input.fastener;
        if (!std::isfinite(fastener.nominal_diameter) || fastener.nominal_diameter < 0.0 ||
            !std::isfinite(fastener.length) || fastener.length < 0.0) {
            set_error(error, "McMaster fastener dimensions must be finite and non-negative");
            return false;
        }
        const std::string thread = normalize_thread_designation(fastener.thread_designation);
        const double diameter_mm = to_millimeters(fastener.nominal_diameter,
                                                  fastener.nominal_diameter_unit);
        const double length_mm = to_millimeters(fastener.length, fastener.length_unit);
        if (!add_text(&definition.attributes, "fastener.thread", "Thread", thread, error) ||
            (fastener.nominal_diameter > 0.0 &&
             !add_number(&definition.attributes, "fastener.nominal_diameter_mm",
                         "Nominal diameter", diameter_mm, "mm",
                         dimension_source_text(fastener.nominal_diameter,
                                               fastener.nominal_diameter_unit), error)) ||
            (fastener.length > 0.0 &&
             !add_number(&definition.attributes, "fastener.length_mm", "Length", length_mm,
                         "mm", dimension_source_text(fastener.length,
                                                      fastener.length_unit), error)) ||
            !add_text(&definition.attributes, "fastener.head_style", "Head style",
                      fastener.head_style, error) ||
            !add_text(&definition.attributes, "fastener.drive_style", "Drive style",
                      fastener.drive_style, error) ||
            !add_text(&definition.attributes, "material", "Material", fastener.material,
                      error) ||
            !add_text(&definition.attributes, "finish", "Finish", fastener.finish, error))
            return false;
        add_tag(&definition.tags, fastener.material);
        add_tag(&definition.tags, fastener.finish);
        if (!thread.empty() || diameter_mm > 0.0) {
            PortDefinition port;
            port.key = "fastener.axis";
            port.label = "Fastener axis";
            port.kind = PortKind::Fastener;
            port.interface_key = thread.empty() ? "fastener" : "thread:" + thread;
            port.gender = fastener.thread_gender;
            port.thread = thread;
            port.diameter_mm = diameter_mm;
            definition.ports.push_back(std::move(port));
        }
    }
    if (input.downloaded_step) {
        if (!validate_registered_asset(*input.downloaded_step, error)) return false;
        if (input.downloaded_step->geometry.format != "step" ||
            !input.downloaded_step->geometry.exact_cad) {
            set_error(error, "McMaster downloaded CAD must be registered as exact STEP");
            return false;
        }
        definition.geometry = input.downloaded_step->geometry;
        if (!add_text(&definition.attributes, "asset.provenance", "CAD provenance",
                      input.downloaded_step->provenance, error) ||
            !add_text(&definition.attributes, "asset.recorded_at_utc", "CAD recorded",
                      input.downloaded_step->recorded_at_utc, error))
            return false;
    }
    if (!append_offers(input.offers, "mcmaster", part_number, input.product_url,
                       &definition, error))
        return false;
    *out = std::move(definition);
    return true;
}

bool make_procurement_record(const ComponentDefinition& definition,
                             Id record_id,
                             const ProcurementOrderInput& input,
                             ProcurementRecord* out,
                             std::string* error) {
    if (out) *out = {};
    if (error) error->clear();
    if (!out) {
        set_error(error, "procurement record output pointer is null");
        return false;
    }
    if (record_id == kInvalidId || definition.key.empty() ||
        definition.supplier_part.supplier.empty() || definition.supplier_part.sku.empty()) {
        set_error(error, "procurement record requires an ID and canonical supplier definition");
        return false;
    }
    if (!std::isfinite(input.quantity) || input.quantity <= 0.0 ||
        !std::isfinite(input.unit_price) || input.unit_price < 0.0) {
        set_error(error, "procurement quantity and unit price must be valid");
        return false;
    }
    if (input.unit_price > 0.0 && input.currency.empty()) {
        set_error(error, "priced procurement records require a currency");
        return false;
    }
    const bool ordered = input.status == ProcurementStatus::Ordered ||
                         input.status == ProcurementStatus::Shipped ||
                         input.status == ProcurementStatus::Delivered;
    if (ordered && input.ordered_at_utc.empty()) {
        set_error(error, "ordered, shipped, and delivered records require ordered_at_utc");
        return false;
    }
    if (input.status == ProcurementStatus::Delivered && input.delivered_at_utc.empty()) {
        set_error(error, "delivered records require delivered_at_utc");
        return false;
    }

    ProcurementRecord record;
    record.id = record_id;
    record.definition_key = definition.key;
    record.instance = input.instance;
    record.supplier = definition.supplier_part.supplier;
    record.sku = definition.supplier_part.sku;
    record.product_url = definition.supplier_part.product_url;
    record.quantity = input.quantity;
    record.status = input.status;
    record.quote_or_order_no = input.quote_or_order_no;
    record.ordered_at_utc = input.ordered_at_utc;
    record.expected_delivery = input.expected_delivery;
    record.delivered_at_utc = input.delivered_at_utc;
    record.tracking = input.tracking;
    record.unit_price = input.unit_price;
    record.currency = ascii_upper(trim(input.currency));
    record.notes = input.notes;
    *out = std::move(record);
    return true;
}

} // namespace photon::rechner
