/// @file
/// @brief Defines PreferredLanguage, the language trophy text is asked for in.
#pragma once

#include <libchiaking/platform/runtime/threading.hpp>

#include <string>
#include <string_view>

namespace libchiaking::trophies {

/// @brief The language trophy names and descriptions are asked for in, such
/// as `pt-BR`, shared by every request a Trophies service sends.
///
/// Empty asks for nothing, so PSN answers in the account's own language. Safe
/// to read and change from any thread.
class PreferredLanguage {
 public:
  /// @brief Starts with no language.
  ///
  /// @param threading Makes the lock. Must outlive the language.
  explicit PreferredLanguage(platform::ThreadingProvider& threading)
      : mutex_(threading) {}

  /// @brief Replaces the language.
  ///
  /// @param language The language tag; empty for none.
  void prefer(std::string_view language) {
    const platform::Lock held{mutex_};
    tag_ = language;
  }

  /// @brief The language now preferred.
  ///
  /// @return The language tag, empty when none is set.
  [[nodiscard]] auto current() const -> std::string {
    const platform::Lock held{mutex_};
    return tag_;
  }

 private:
  /// @brief Guards tag_.
  mutable platform::Mutex mutex_;
  /// @brief The language tag.
  std::string tag_;
};

}  // namespace libchiaking::trophies
