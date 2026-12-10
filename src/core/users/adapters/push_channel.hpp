/// @file
/// @brief Declares PushChannel, the account's one PSN push connection, which
/// hands every notification to each part of the library listening for the
/// account.
#pragma once

#include "libchiaking/detail/expected.hpp"
#include "libchiaking/detail/users/ps_user.hpp"
#include "libchiaking/platform/runtime/clock_provider.hpp"
#include "libchiaking/platform/runtime/threading.hpp"
#include "libchiaking/platform/websocket/provider.hpp"
#include "src/core/psn/rest/push/push.hpp"
#include "src/core/users/model/push_channel_lifecycle.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::platform {
class DiagnosticsProvider;
class HttpProvider;
}  // namespace libchiaking::platform

namespace libchiaking::users {

/// @brief The account's PSN push channel, opened as a mobile client with the
/// app token, and shared by everyone listening for the account: the alerts
/// watch and each party voice chat.
///
/// When a push connection comes up after a party membership was made, PSN can
/// drop that membership. So the channel makes one connection for all its
/// listeners: it connects
/// when the first listener subscribes, connects again only after an attempt
/// failed or the open connection dropped (push_channel::PushChannelLifecycle
/// decides when), and closes once the last subscription ends. A listener that
/// subscribes while the connection is open is told so at once, and nothing new
/// is opened for it.
///
/// Each PsUser::Core owns one, so every part of the library reaches the same
/// one through of(). One thread, started with the first subscription and
/// joined when the last ends, owns the machine, reads the connection and tells
/// the listeners. Safe to use from several threads.
class PushChannel {
 public:
  /// @brief What a listener is told about the connection. Plain data.
  struct News {
    /// @brief The kinds of news.
    enum class Kind : std::uint8_t {
      /// @brief The connection is open, and the listener heard of nothing
      /// failing before.
      opened,
      /// @brief The connection is open after an attempt failed or the
      /// connection dropped while the listener listened; pushes sent
      /// meanwhile were missed.
      reopened,
      /// @brief An attempt to connect failed; another follows after a rest.
      open_failed,
      /// @brief The open connection dropped; another attempt follows after a
      /// rest.
      dropped,
    };

    /// @brief What happened.
    Kind kind{Kind::opened};
    /// @brief Why the attempt failed, for Kind::open_failed.
    std::optional<Unanswered> why;
  };

  /// @brief Told of each push and of the connection's news, on the channel's
  /// thread, except the News::Kind::opened told to a listener that subscribes
  /// while the connection is open, which comes on the subscribing thread
  /// before subscribe() returns.
  ///
  /// The channel holds its locks during every call. Each call must return
  /// quickly and must not subscribe to the channel or end a subscription of
  /// it, which would deadlock; for the same reason a listener must not hold a
  /// lock its calls take while it subscribes or ends a subscription.
  class Listener {
   public:
    /// @brief Releases the listener.
    virtual ~Listener() = default;
    /// @brief A notification arrived.
    ///
    /// @param push The notification.
    virtual void on_push(const psn::rest::Notification& push) = 0;
    /// @brief The connection's state changed.
    ///
    /// @param news What happened.
    virtual void on_news(const News& news) = 0;
  };

  /// @brief Why a subscription was refused.
  enum class Refusal : std::uint8_t {
    /// @brief The channel is open through another WebSocket provider.
    other_provider,
    /// @brief The channel's thread could not be started.
    no_thread,
  };

  /// @brief A listener's place on the channel; ending it stops the listener
  /// hearing anything and, for the last one, closes the connection.
  ///
  /// Move-only. It must end before the user it was made for goes.
  class Subscription {
   public:
    /// @brief Takes over another subscription, which then holds none.
    ///
    /// @param other The subscription.
    Subscription(Subscription&& other) noexcept;
    /// @brief Ends this subscription, then takes over another.
    ///
    /// @param other The subscription.
    /// @return This subscription.
    auto operator=(Subscription&& other) noexcept -> Subscription&;
    /// @brief Not copyable.
    Subscription(const Subscription&) = delete;
    /// @brief Not copyable.
    ///
    /// @return Never returns.
    auto operator=(const Subscription&) -> Subscription& = delete;
    /// @brief Ends the subscription; once it returns the listener is told
    /// nothing more. The last one waits for the connection to close.
    ~Subscription();

   private:
    friend class PushChannel;

    /// @brief Holds a place on a channel.
    ///
    /// @param channel The channel.
    /// @param id The place.
    Subscription(PushChannel& channel, std::uint64_t id) noexcept;
    /// @brief Ends the subscription, if it holds one.
    void end() noexcept;

    /// @brief The channel; null once moved from or ended.
    PushChannel* channel_{};
    /// @brief The listener's place on it.
    std::uint64_t id_{};
  };

  /// @brief Prepares a channel that holds nothing.
  ///
  /// @param http Carries the push server lookup; must outlive this object.
  /// @param threading Starts the thread and makes the locks; must outlive
  ///     this object.
  /// @param clock Measures the rests; must outlive this object.
  /// @param log Where the channel logs; may be null.
  /// @param timings How long the channel rests before connecting again.
  PushChannel(platform::HttpProvider& http,
              platform::ThreadingProvider& threading,
              const platform::ClockProvider& clock,
              platform::DiagnosticsProvider* log,
              push_channel::Timings timings = {});
  /// @brief Stops the thread if one still runs.
  ~PushChannel();
  /// @brief Not copyable.
  PushChannel(const PushChannel&) = delete;
  /// @brief Not copyable.
  ///
  /// @return Never returns.
  auto operator=(const PushChannel&) -> PushChannel& = delete;

  /// @brief Changes how long the channel rests, from the next time its
  /// thread starts; for hosts and tests that want other pauses.
  ///
  /// @param timings The rests.
  void use_timings(push_channel::Timings timings);

  /// @brief Finds a user's channel.
  ///
  /// @param user A user handed out by SignedInUsers.
  /// @return The channel, which lives as long as the user.
  static auto of(PsUser& user) noexcept -> PushChannel&;

  /// @brief Starts listening for a user's pushes.
  ///
  /// The first subscription starts the channel's thread, which looks up the
  /// push server with the user's app token and connects; the listener is told
  /// News::Kind::opened or News::Kind::open_failed when that attempt ends.
  /// While the connection is open the listener is told News::Kind::opened
  /// before this returns, and nothing new is opened. While the channel rests
  /// after a failure or a drop, the first new listener since the connection
  /// was last open makes it connect again at once; later ones wait out the
  /// rest. Returns without waiting for a connection.
  ///
  /// @param user The user; must outlive the subscription.
  /// @param websocket Opens the connection; every subscription of one user
  ///     open at a time names the same provider, and it must outlive the
  ///     subscription.
  /// @param listener Told of every push and every change; must outlive the
  ///     subscription.
  /// @return The subscription.
  /// @retval Refusal::other_provider The channel is open through another
  ///     provider.
  /// @retval Refusal::no_thread The thread could not be started.
  [[nodiscard]] static auto subscribe(PsUser& user,
                                      platform::WebSocketProvider& websocket,
                                      Listener& listener)
      -> Expected<Subscription, Refusal>;

 private:
  /// @brief A listener and what it has been told. Plain data.
  struct Place {
    /// @brief The subscription's id.
    std::uint64_t id{};
    /// @brief The listener.
    Listener* listener{};
    /// @brief The number of the last opening it was told of; 0 for none.
    std::uint64_t told_open{};
    /// @brief Whether it heard of a failed attempt or a drop since it was
    /// last told the connection is open, so the next opening is a reopening.
    bool missed{};
  };

  /// @brief Adds a listener, starting the thread for the first.
  ///
  /// @param user The user.
  /// @param websocket Opens the connection.
  /// @param listener The listener.
  /// @return The subscription.
  /// @retval Refusal As subscribe().
  auto add(PsUser& user, platform::WebSocketProvider& websocket,
           Listener& listener) -> Expected<Subscription, Refusal>;
  /// @brief Removes a listener, stopping and joining the thread after the
  /// last.
  ///
  /// @param id The subscription's id.
  void remove(std::uint64_t id) noexcept;
  /// @brief The thread's body: runs the machine until it is closed.
  ///
  /// @param user The user.
  /// @param websocket Opens the connection.
  /// @param stop Fires when the last subscription ends.
  void run(PsUser& user, platform::WebSocketProvider& websocket,
           const platform::StopToken& stop);
  /// @brief Carries out one effect, feeding back its result.
  ///
  /// @param effect The effect.
  /// @param machine The machine.
  /// @param connection The open connection, if any.
  /// @param user The user.
  /// @param websocket Opens the connection.
  /// @param stop Fires when the last subscription ends.
  void carry_out(const push_channel::Effect& effect,
                 push_channel::PushChannelLifecycle& machine,
                 std::unique_ptr<platform::WebSocketConnection>& connection,
                 PsUser& user, platform::WebSocketProvider& websocket,
                 const platform::StopToken& stop);
  /// @brief Looks up the push server and connects as a mobile client.
  ///
  /// @param user The user.
  /// @param websocket Opens the connection.
  /// @param stop Cancels both.
  /// @return The connection.
  /// @retval Unanswered The token, the lookup or the connection failed.
  auto open(PsUser& user, platform::WebSocketProvider& websocket,
            const platform::StopToken& stop)
      -> Expected<std::unique_ptr<platform::WebSocketConnection>, Unanswered>;
  /// @brief Waits out a rest and feeds what ended it.
  ///
  /// @param rest The rest.
  /// @param machine The machine.
  /// @param stop Fires when the last subscription ends.
  void rest_out(const push_channel::Rest& rest,
                push_channel::PushChannelLifecycle& machine,
                const platform::StopToken& stop);
  /// @brief Tells every listener the machine's news.
  ///
  /// @param told The news.
  void announce(const push_channel::Announce& told);
  /// @brief Hands a notification to every listener.
  ///
  /// @param push The notification.
  void deliver(const psn::rest::Notification& push);
  /// @brief Records where the channel stands, for subscribe().
  ///
  /// @param stage The stage.
  void project(push_channel::Stage stage);
  /// @brief Logs a line at info level, when there is a log.
  ///
  /// @param text The line.
  void note(const std::string& text) const;
  /// @brief Names a WebSocket failure for the log.
  ///
  /// @param error The failure.
  /// @return A short lowercase description.
  static auto websocket_failure(platform::WebSocketError error) noexcept
      -> std::string_view;

  /// @brief Carries the push server lookup.
  platform::HttpProvider& http_;
  /// @brief Starts the thread and makes the locks.
  platform::ThreadingProvider& threading_;
  /// @brief Measures the rests.
  const platform::ClockProvider& clock_;
  /// @brief Where the channel logs; may be null.
  platform::DiagnosticsProvider* log_;
  /// @brief How long the channel rests. Guarded by #mutex_.
  push_channel::Timings timings_;
  /// @brief When the open connection opened, in microseconds on #clock_.
  /// Used by the channel's thread only.
  std::uint64_t opened_at_{};
  /// @brief Held by subscribe and by the end of a subscription for their
  /// whole length, so the thread is started and joined by one at a time.
  platform::Mutex membership_;
  /// @brief Guards everything below.
  mutable platform::Mutex mutex_;
  /// @brief Wakes a rest when a listener subscribes.
  platform::ConditionVariable ready_;
  /// @brief The listeners, in subscription order.
  std::vector<Place> places_;
  /// @brief The id the next subscription gets.
  std::uint64_t next_id_{1};
  /// @brief Where the channel stands, as the thread last recorded it.
  push_channel::Stage stage_{push_channel::Stage::closed};
  /// @brief How many times the connection opened since the thread started.
  std::uint64_t openings_{};
  /// @brief Subscriptions made while the channel rests, which cut the rest
  /// short.
  std::uint64_t arrivals_{};
  /// @brief The provider the running thread connects through; null when no
  /// thread runs.
  platform::WebSocketProvider* websocket_{};
  /// @brief The thread; runs from the first subscription until the last
  /// ends. Guarded by #membership_.
  platform::Thread thread_;
};

}  // namespace libchiaking::users
