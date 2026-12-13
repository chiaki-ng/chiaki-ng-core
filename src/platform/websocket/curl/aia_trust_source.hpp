/// @file
/// @brief Defines AiaTrustSource, the roots an AIA retry trusts.
#pragma once

#include "aia_chain.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace libchiaking::platform::detail {

/// @brief Where the roots come from when a connect is retried with
/// intermediate certificates fetched through AIA, and how that retry hands
/// them to libcurl.
///
/// Chosen once per connect by select(), from libcurl's TLS backend and the CA
/// locations it reports.
class AiaTrustSource {
 public:
  /// @brief Not copyable; owned through std::unique_ptr.
  AiaTrustSource(const AiaTrustSource&) = delete;
  /// @brief Not copy-assignable; owned through std::unique_ptr.
  auto operator=(const AiaTrustSource&) -> AiaTrustSource& = delete;
  /// @brief Destroys the source.
  virtual ~AiaTrustSource() = default;

  /// @brief Picks the source for the libcurl in use.
  ///
  /// @return The libnx, Schannel, CA file or native store source, or one
  ///     that is unavailable when none of them can be used.
  [[nodiscard]] static auto select() -> std::unique_ptr<AiaTrustSource>;

  /// @brief Whether a retry with fetched intermediates can be made.
  ///
  /// @return False for the unavailable source.
  [[nodiscard]] auto available() const noexcept -> bool { return available_; }
  /// @brief The roots fetched intermediates are checked against.
  ///
  /// @return The trust, living as long as the source.
  [[nodiscard]] auto trust() const noexcept -> const AiaTrust& { return trust_; }
  /// @brief The CA bundle handed to libcurl for the retry.
  ///
  /// @param intermediates The fetched intermediates as PEM.
  /// @return The bundle, or nothing when there are no intermediates or the
  ///     roots cannot be read.
  [[nodiscard]] virtual auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> = 0;
  /// @brief The `CURLOPT_SSL_OPTIONS` the retry is made with.
  ///
  /// @return The option bits.
  [[nodiscard]] virtual auto ssl_options() const noexcept -> long = 0;
  /// @brief Names the source for the log.
  ///
  /// @return A short name, such as `ca file`.
  [[nodiscard]] virtual auto name() const noexcept -> std::string_view = 0;

 protected:
  /// @brief Builds a source.
  ///
  /// @param trust The roots fetched intermediates are checked against.
  /// @param available Whether a retry can be made.
  AiaTrustSource(AiaTrust trust, bool available) noexcept
      : trust_(std::move(trust)), available_(available) {}

 private:
  class CaFile;
  class NativeStore;
  class DefaultPaths;
  class SecureChannel;
  class Libnx;
  class Unavailable;

  /// @brief Whether libcurl accepts `CURLOPT_CAINFO_BLOB`.
  ///
  /// @return True when a probe handle takes the option.
  static auto blob_supported() noexcept -> bool;
  /// @brief Whether libcurl's TLS backend string names a backend.
  ///
  /// @param backend libcurl's `ssl_version`.
  /// @param name The backend looked for.
  /// @return True when `backend` contains `name`.
  static auto backend_named(std::string_view backend, std::string_view name) noexcept -> bool;

  /// @brief The roots fetched intermediates are checked against.
  AiaTrust trust_;
  /// @brief Whether a retry can be made.
  bool available_;
};

}  // namespace libchiaking::platform::detail
