/// @file
/// @brief Declares TrophyLanguage, the language trophy texts are asked for in.
#pragma once

#include <libchiaking/platform/runtime/threading.hpp>

#include <string>
#include <utility>

namespace libchiaking::trophies::usecases {

/// @brief The language trophy names and descriptions are asked for in, such
/// as `pt-BR`; empty asks for the account's own language.
///
/// Set from the app's thread and read by every fetch, so it is guarded.
class TrophyLanguage {
 public:
  /// @brief Starts with no language.
  ///
  /// @param threading Provider the guard is made with. Must outlive this
  ///     object.
  explicit TrophyLanguage(platform::ThreadingProvider& threading)
      : lock_(threading) {}

  /// @brief Sets the language later fetches ask for.
  ///
  /// @param language The language tag; empty for none.
  void prefer(std::string language) {
    const platform::Lock held{lock_};
    tag_ = std::move(language);
  }

  /// @brief The language set last.
  ///
  /// @return The language tag; empty when none.
  [[nodiscard]] auto tag() const -> std::string {
    const platform::Lock held{lock_};
    return tag_;
  }

 private:
  /// @brief Guards tag_.
  mutable platform::Mutex lock_;
  /// @brief The language tag; empty for none.
  std::string tag_;
};

}  // namespace libchiaking::trophies::usecases
