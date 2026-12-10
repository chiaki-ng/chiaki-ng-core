#pragma once

#include "aia_chain.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace libchiaking::platform::detail {

class AiaTrustSource {
 public:
  AiaTrustSource(const AiaTrustSource&) = delete;
  auto operator=(const AiaTrustSource&) -> AiaTrustSource& = delete;
  virtual ~AiaTrustSource() = default;

  [[nodiscard]] static auto select() -> std::unique_ptr<AiaTrustSource>;

  [[nodiscard]] auto available() const noexcept -> bool { return available_; }
  [[nodiscard]] auto trust() const noexcept -> const AiaTrust& { return trust_; }
  [[nodiscard]] virtual auto bundle(std::string_view intermediates) const
      -> std::optional<std::string> = 0;
  [[nodiscard]] virtual auto ssl_options() const noexcept -> long = 0;
  [[nodiscard]] virtual auto name() const noexcept -> std::string_view = 0;

 protected:
  AiaTrustSource(AiaTrust trust, bool available) noexcept
      : trust_(std::move(trust)), available_(available) {}

 private:
  class CaFile;
  class NativeStore;
  class DefaultPaths;
  class SecureChannel;
  class Libnx;
  class Unavailable;

  static auto blob_supported() noexcept -> bool;
  static auto backend_named(std::string_view backend, std::string_view name) noexcept -> bool;

  AiaTrust trust_;
  bool available_;
};

}  // namespace libchiaking::platform::detail
