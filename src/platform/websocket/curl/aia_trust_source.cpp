#include "aia_trust_source.hpp"
#include "src/core/utils/memory/c_handle.hpp"

#include <curl/curl.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace libchiaking::platform::detail {

class AiaTrustSource::CaFile final : public AiaTrustSource {
 public:
  explicit CaFile(AiaTrust trust) noexcept
      : AiaTrustSource(std::move(trust), true) {}

  auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> override {
    return with_ca_file(trust().ca_file, intermediates);
  }

  /// @brief Reads a CA file and appends the intermediates to its roots.
  ///
  /// @param ca_file The CA file.
  /// @param intermediates The recovered intermediates, as PEM.
  /// @return The bundle; nothing without intermediates or when the file
  ///     cannot be read.
  static auto with_ca_file(const std::string& ca_file,
                           std::string_view intermediates)
      -> std::optional<std::string> {
    if (intermediates.empty()) return std::nullopt;
    std::FILE* file = std::fopen(ca_file.c_str(), "rb");
    if (file == nullptr) return std::nullopt;
    std::string bundle;
    std::array<char, chunk_size> chunk{};
    std::size_t read = 0;
    while ((read = std::fread(chunk.data(), 1, chunk.size(), file)) > 0)
      bundle.append(chunk.data(), read);
    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) return std::nullopt;
    bundle.push_back('\n');
    bundle += intermediates;
    return bundle;
  }

  auto ssl_options() const noexcept -> long override {
    return static_cast<long>(CURLSSLOPT_NO_PARTIALCHAIN);
  }

  auto name() const noexcept -> std::string_view override {
    return "ca file";
  }

 private:
  static constexpr std::size_t chunk_size = 16384;
};

class AiaTrustSource::NativeStore final : public AiaTrustSource {
 public:
  explicit NativeStore(AiaTrust trust) noexcept
      : AiaTrustSource(std::move(trust), true) {}

  auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> override {
    if (intermediates.empty()) return std::nullopt;
    auto roots = AiaChain::pem(trust().roots);
    if (!roots || roots->empty()) return std::nullopt;
    if (roots->back() != '\n') roots->push_back('\n');
    *roots += intermediates;
    return roots;
  }

  auto ssl_options() const noexcept -> long override {
    return static_cast<long>(CURLSSLOPT_NO_PARTIALCHAIN);
  }

  auto name() const noexcept -> std::string_view override {
    return "native store";
  }
};

class AiaTrustSource::DefaultPaths final : public AiaTrustSource {
 public:
  explicit DefaultPaths(AiaTrust trust) noexcept
      : AiaTrustSource(std::move(trust), true) {}

  auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> override {
    // Without a default CA file the roots come from the CA directory, which
    // libcurl still loads beside the blob.
    if (trust().ca_file.empty())
      return intermediates.empty()
                 ? std::nullopt
                 : std::optional<std::string>{std::string(intermediates)};
    return CaFile::with_ca_file(trust().ca_file, intermediates);
  }

  auto ssl_options() const noexcept -> long override {
    return static_cast<long>(CURLSSLOPT_NO_PARTIALCHAIN);
  }

  auto name() const noexcept -> std::string_view override {
    return "default paths";
  }
};

class AiaTrustSource::SecureChannel final : public AiaTrustSource {
 public:
  explicit SecureChannel(AiaTrust trust) noexcept
      : AiaTrustSource(std::move(trust), true) {}

  auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> override {
    if (intermediates.empty()) return std::nullopt;
    return std::string(intermediates);
  }

  auto ssl_options() const noexcept -> long override {
    return static_cast<long>(CURLSSLOPT_NO_PARTIALCHAIN) | aia_option;
  }

  auto name() const noexcept -> std::string_view override {
    return "schannel";
  }

#if defined(CURLSSLOPT_SCHANNEL_AIA)
  static constexpr long aia_option = CURLSSLOPT_SCHANNEL_AIA;
#else
  static constexpr long aia_option = 0;
#endif
};

class AiaTrustSource::Libnx final : public AiaTrustSource {
 public:
  Libnx() noexcept : AiaTrustSource(AiaTrust{}, true) {}

  auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> override {
    if (intermediates.empty()) return std::nullopt;
    return std::string(intermediates);
  }

  auto ssl_options() const noexcept -> long override {
    return static_cast<long>(CURLSSLOPT_NO_PARTIALCHAIN);
  }

  auto name() const noexcept -> std::string_view override { return "libnx"; }
};

class AiaTrustSource::Unavailable final : public AiaTrustSource {
 public:
  Unavailable() noexcept : AiaTrustSource(AiaTrust{}, false) {}

  auto bundle(std::string_view) const -> std::optional<std::string> override {
    return std::nullopt;
  }

  auto ssl_options() const noexcept -> long override { return 0; }

  auto name() const noexcept -> std::string_view override {
    return "unavailable";
  }
};

auto AiaTrustSource::blob_supported() noexcept -> bool {
  const memory::CHandle<CURL, curl_easy_cleanup> probe{curl_easy_init()};
  return probe && curl_easy_setopt(probe.get(), CURLOPT_CAINFO_BLOB,
                                   static_cast<curl_blob*>(nullptr)) == CURLE_OK;
}

auto AiaTrustSource::backend_named(std::string_view backend,
                                   std::string_view name) noexcept -> bool {
  return backend.find(name) != std::string_view::npos;
}

auto AiaTrustSource::select() -> std::unique_ptr<AiaTrustSource> {
  const curl_version_info_data* version = curl_version_info(CURLVERSION_NOW);
  if (version == nullptr || version->ssl_version == nullptr)
    return std::make_unique<Unavailable>();
  const memory::CHandle<CURL, curl_easy_cleanup> probe{curl_easy_init()};
  if (!probe) return std::make_unique<Unavailable>();
  char* file = nullptr;
  char* path = nullptr;
  if (curl_easy_getinfo(probe.get(), CURLINFO_CAINFO, &file) != CURLE_OK ||
      curl_easy_getinfo(probe.get(), CURLINFO_CAPATH, &path) != CURLE_OK)
    return std::make_unique<Unavailable>();
  const std::string_view backend{version->ssl_version};
  if (backend_named(backend, "libnx")) return std::make_unique<Libnx>();
  if (backend_named(backend, "Schannel")) {
    if (SecureChannel::aia_option == 0 || file != nullptr)
      return std::make_unique<Unavailable>();
    AiaTrust trust;
    trust.roots = AiaChain::native_roots();
    if (trust.roots.empty()) return std::make_unique<Unavailable>();
    return std::make_unique<SecureChannel>(std::move(trust));
  }
  AiaTrust located_trust;
  if (file != nullptr) located_trust.ca_file = file;
  if (path != nullptr) located_trust.ca_path = path;

  if (!blob_supported()) return std::make_unique<Unavailable>();
  std::error_code error;
  if (!located_trust.ca_file.empty() &&
      std::filesystem::is_regular_file(located_trust.ca_file, error))
    return std::make_unique<CaFile>(std::move(located_trust));
  AiaTrust trust;
  trust.roots = AiaChain::native_roots();
  if (!trust.roots.empty())
    return std::make_unique<NativeStore>(std::move(trust));
  // An OpenSSL libcurl built with neither a CA file nor a CA directory (as
  // nixpkgs builds it, with --with-ca-fallback) verifies against OpenSSL's
  // default paths. The platform's CMake turns this off where libcurl verifies
  // otherwise, such as through SecTrust on Apple.
#if !defined(LIBCHIAKING_CURL_AIA_DEFAULT_PATHS)
  const bool openssl_defaults = false;
#else
  const bool openssl_defaults =
      file == nullptr && path == nullptr &&
      (backend_named(backend, "OpenSSL") || backend_named(backend, "LibreSSL") ||
       backend_named(backend, "BoringSSL") || backend_named(backend, "quictls") ||
       backend_named(backend, "AWS-LC"));
#endif
  if (!openssl_defaults) return std::make_unique<Unavailable>();
  AiaTrust defaults = AiaChain::default_locations();
  if (defaults.ca_file.empty() && defaults.ca_path.empty())
    return std::make_unique<Unavailable>();
  return std::make_unique<DefaultPaths>(std::move(defaults));
}

}  // namespace libchiaking::platform::detail
