#include "src/core/consoles/usecases/push_alerts.hpp"

#include "libchiaking/platform/diagnostics/provider.hpp"
#include "libchiaking/platform/websocket/provider.hpp"
#include "src/core/consoles/usecases/invitations.hpp"
#include "src/core/net/transport/http/client.hpp"
#include "src/core/psn/rest/push/push.hpp"
#include "src/core/utils/containers/bounded_queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace libchiaking::consoles::usecases {

class PushAlerts::Inbox final : public users::PushChannel::Listener {
 public:
  /// @brief Stands for the items dropped while the inbox was full, ahead of
  /// those still held. Plain data.
  struct Overflow {};

  /// @brief A push, a change of the channel, or word that items were dropped.
  using Item = std::variant<psn::rest::Notification, users::PushChannel::News,
                            Overflow>;

  /// @brief Makes an empty inbox.
  ///
  /// @param threading Makes the lock.
  /// @param clock Measures the waits.
  Inbox(platform::ThreadingProvider& threading,
        const platform::ClockProvider& clock)
      : mutex_(threading),
        ready_(threading, clock),
        held_(most_held,
              containers::BoundedQueue<Item>::WhenFull::shed_oldest) {}

  /// @brief Holds a copy of a push the watch handles, an invitation or a
  /// message, and lets every other push go, so party signalling never fills
  /// the inbox.
  ///
  /// @param push The push.
  void on_push(const psn::rest::Notification& push) override {
    const auto type = push.type();
    if (type != psn::rest::NotificationType::invitation_created &&
        type != psn::rest::NotificationType::lounge_group_changed)
      return;
    hold(push.clone());
  }

  /// @brief Holds the news.
  ///
  /// @param news The news.
  void on_news(const users::PushChannel::News& news) override { hold(news); }

  /// @brief Waits for the oldest item held, telling of dropped items first.
  ///
  /// @param stop Ends the wait.
  /// @return The item, Overflow when items were dropped since the last call,
  ///     or nothing once stopped.
  auto next(const platform::StopToken& stop) -> std::optional<Item> {
    platform::Lock lock{mutex_};
    while (held_.empty() && !overflowed_ && !stop.stop_requested())
      static_cast<void>(ready_.wait_for(lock, wait_slice, stop, [this] {
        return !held_.empty() || overflowed_;
      }));
    if (stop.stop_requested()) return std::nullopt;
    if (std::exchange(overflowed_, false)) return Item{Overflow{}};
    return held_.take();
  }

 private:
  /// @brief How long one wait lasts before the stop is checked again.
  static constexpr std::chrono::seconds wait_slice{1};

  /// @brief Holds an item, dropping the oldest when full and noting that it
  /// did, and wakes next().
  ///
  /// @param item The item.
  void hold(Item item) {
    {
      const platform::Lock lock{mutex_};
      const auto dropped = held_.shed();
      static_cast<void>(held_.push(std::move(item)));
      if (held_.shed() != dropped) overflowed_ = true;
    }
    ready_.notify_all();
  }

  /// @brief Guards #held_.
  platform::Mutex mutex_;
  /// @brief Wakes next().
  platform::ConditionVariable ready_;
  /// @brief The items, oldest first.
  containers::BoundedQueue<Item> held_;
  /// @brief Whether items were dropped since next() last told of it.
  bool overflowed_{};
};

PushAlerts::PushAlerts(platform::HttpProvider& http,
                       platform::WebSocketProvider& websocket,
                       platform::ThreadingProvider& threading,
                       const platform::ClockProvider& clock,
                       net::http::Waiter& waiter,
                       platform::DiagnosticsProvider* log) noexcept
    : http_(http),
      websocket_(websocket),
      threading_(threading),
      clock_(clock),
      waiter_(waiter),
      log_(log) {}

auto PushAlerts::run(users::PsUser& user, AlertWatcher& watcher,
                     const platform::StopToken& stop)
    -> Expected<void, users::Unanswered> {
  Invitations invitations{http_, clock_, log_, waiter_};
  auto first = invitations.list(user, stop);
  if (!first) {
    note("[ALERTS] watch ended: the first listing failed, HTTP " +
         std::to_string(first.error().http_status));
    return unexpected(first.error());
  }
  std::set<std::string, std::less<>> known;
  for (const auto& invitation : first.value())
    if (invitation.kind == GameInvitation::Kind::game)
      known.insert(invitation.session_id);
  Inbox inbox{threading_, clock_};
  auto subscription =
      users::ConsoleCalls{user}.listen_for_pushes(websocket_, inbox);
  if (!subscription) {
    note("[ALERTS] watch ended: the push channel cannot be listened on");
    return unexpected(
        users::Unanswered{users::Unanswered::Reason::unavailable});
  }
  using Kind = users::PushChannel::News::Kind;
  std::optional<std::uint64_t> failing_since;
  while (auto item = inbox.next(stop)) {
    if (auto* push = std::get_if<psn::rest::Notification>(&*item)) {
      handle(*push, user, watcher, known, stop);
      continue;
    }
    if (std::holds_alternative<Inbox::Overflow>(*item)) {
      failing_since.reset();
      note("[ALERTS] pushes came faster than they were handled, listing what "
           "was missed");
      catch_up(user, watcher, known, stop);
      continue;
    }
    const auto& news = std::get<users::PushChannel::News>(*item);
    switch (news.kind) {
      case Kind::opened:
        failing_since.reset();
        note("[ALERTS] listening for pushes");
        break;
      case Kind::reopened:
        failing_since.reset();
        note("[ALERTS] listening for pushes again, listing what was missed");
        catch_up(user, watcher, known, stop);
        break;
      case Kind::dropped:
        if (!failing_since) failing_since = clock_.now_microseconds();
        note("[ALERTS] push channel dropped");
        break;
      case Kind::open_failed: {
        const auto why = news.why.value_or(users::Unanswered{});
        note("[ALERTS] push channel did not open, HTTP " +
             std::to_string(why.http_status) +
             (why.is_cancelled() ? ", cancelled" : ""));
        const auto current = clock_.now_microseconds();
        if (!failing_since) failing_since = current;
        if (std::chrono::microseconds{static_cast<std::int64_t>(
                current - *failing_since)} >= give_up_after) {
          note("[ALERTS] watch ended: the push channel stayed closed");
          return unexpected(why);
        }
        break;
      }
    }
  }
  note("[ALERTS] watch stopped");
  return {};
}

auto PushAlerts::arrivals(const std::vector<GameInvitation>& listed,
                          std::set<std::string, std::less<>>& known)
    -> std::vector<GameInvitation> {
  std::vector<GameInvitation> arrived;
  for (const auto& invitation : listed) {
    if (invitation.kind == GameInvitation::Kind::party && !invitation.unread)
      continue;
    const bool fresh = known.insert(invitation.session_id).second;
    if (fresh && invitation.unread) arrived.push_back(invitation);
  }
  return arrived;
}

void PushAlerts::catch_up(users::PsUser& user, AlertWatcher& watcher,
                          std::set<std::string, std::less<>>& known,
                          const platform::StopToken& stop) {
  Invitations invitations{http_, clock_, log_, waiter_};
  auto listed = invitations.list(user, stop);
  if (!listed) {
    note("[ALERTS] listing after the gap failed, HTTP " +
         std::to_string(listed.error().http_status));
    return;
  }
  for (const auto& invitation : arrivals(listed.value(), known))
    tell(invitation, watcher);
}

void PushAlerts::handle(const psn::rest::Notification& push,
                        users::PsUser& user, AlertWatcher& watcher,
                        std::set<std::string, std::less<>>& known,
                        const platform::StopToken& stop) {
  if (push.type() == psn::rest::NotificationType::lounge_group_changed) {
    tell_message(push, user, watcher);
    return;
  }
  if (push.type() != psn::rest::NotificationType::invitation_created) {
    note("[ALERTS] push " + push.data_type() + " ignored");
    return;
  }
  note("[ALERTS] push " + push.data_type());
  auto pushed = push.session_invitation();
  announce(user, watcher, known,
           pushed ? std::optional{std::move(pushed.value())} : std::nullopt,
           stop);
}

void PushAlerts::announce(users::PsUser& user, AlertWatcher& watcher,
                          std::set<std::string, std::less<>>& known,
                          std::optional<psn::rest::SessionInvitation> pushed,
                          const platform::StopToken& stop) {
  Invitations invitations{http_, clock_, log_, waiter_};
  for (const auto pause : reread_pauses) {
    if (pause.count() > 0 &&
        !waiter_.wait_milliseconds(static_cast<int>(pause.count()), stop))
      return;
    auto listed = invitations.list(user, stop);
    const bool party =
        pushed &&
        tell_party(*pushed, listed ? &listed.value() : nullptr, known, watcher);
    pushed.reset();
    if (!listed) {
      if (party) return;
      continue;
    }
    const auto arrived = arrivals(listed.value(), known);
    for (const auto& invitation : arrived) tell(invitation, watcher);
    if (party || !arrived.empty()) return;
  }
}

auto PushAlerts::tell_party(const psn::rest::SessionInvitation& pushed,
                            const std::vector<GameInvitation>* listed,
                            std::set<std::string, std::less<>>& known,
                            AlertWatcher& watcher) const -> bool {
  if (listed != nullptr &&
      std::ranges::any_of(*listed, [&](const GameInvitation& invitation) {
        return invitation.session_id == pushed.session_id &&
               invitation.kind == GameInvitation::Kind::game;
      }))
    return false;
  if (!known.insert(pushed.session_id).second) {
    note("[ALERTS] party invitation already announced");
    return true;
  }
  note("[ALERTS] party invitation arrived");
  watcher.on_party_invitation(
      PartyInvitationAlert{pushed.sender, pushed.session_id});
  return true;
}

void PushAlerts::tell(const GameInvitation& invitation,
                      AlertWatcher& watcher) const {
  if (invitation.kind == GameInvitation::Kind::game) {
    watcher.on_invitation(invitation);
    return;
  }
  note("[ALERTS] party invitation listed");
  watcher.on_party_invitation(
      PartyInvitationAlert{invitation.inviter, invitation.session_id});
}

void PushAlerts::tell_message(const psn::rest::Notification& push,
                              const users::PsUser& user,
                              AlertWatcher& watcher) const {
  auto message = push.lounge_message();
  if (!message) {
    note("[ALERTS] push " + push.data_type() + " without a message");
    return;
  }
  if (message->sender == user.online_id()) {
    note("[ALERTS] push of the user's own message");
    return;
  }
  note("[ALERTS] message arrived");
  watcher.on_message(MessageAlert{std::move(message->sender),
                                  std::move(message->group_id),
                                  std::move(message->thread_id)});
}

void PushAlerts::note(const std::string& text) const {
  if (log_ == nullptr) return;
  log_->write({platform::LogSeverity::info, text});
}

}  // namespace libchiaking::consoles::usecases
