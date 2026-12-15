#include "src/core/users/adapters/push_channel.hpp"

#include "libchiaking/platform/diagnostics/provider.hpp"
#include "src/core/net/transport/http/client.hpp"
#include "src/core/users/adapters/ps_user_core.hpp"
#include "src/core/users/ports/authorised_request.hpp"

#include <algorithm>
#include <type_traits>
#include <utility>
#include <variant>

namespace libchiaking::users {

PushChannel::Subscription::Subscription(PushChannel& channel,
                                        std::uint64_t id) noexcept
    : channel_(&channel), id_(id) {}

PushChannel::Subscription::Subscription(Subscription&& other) noexcept
    : channel_(std::exchange(other.channel_, nullptr)), id_(other.id_) {}

auto PushChannel::Subscription::operator=(Subscription&& other) noexcept
    -> Subscription& {
  if (this != &other) {
    end();
    channel_ = std::exchange(other.channel_, nullptr);
    id_ = other.id_;
  }
  return *this;
}

PushChannel::Subscription::~Subscription() { end(); }

void PushChannel::Subscription::end() noexcept {
  if (channel_ == nullptr) return;
  std::exchange(channel_, nullptr)->remove(id_);
}

PushChannel::PushChannel(platform::HttpProvider& http,
                         platform::ThreadingProvider& threading,
                         const platform::ClockProvider& clock,
                         platform::DiagnosticsProvider* log,
                         push_channel::Timings timings)
    : http_(http),
      threading_(threading),
      clock_(clock),
      log_(log),
      timings_(timings),
      membership_(threading),
      mutex_(threading),
      ready_(threading, clock) {}

PushChannel::~PushChannel() {
  const platform::Lock lock{membership_};
  if (!thread_.joinable()) return;
  static_cast<void>(thread_.request_stop());
  ready_.notify_all();
  static_cast<void>(thread_.join());
}

void PushChannel::use_timings(push_channel::Timings timings) {
  const platform::Lock lock{mutex_};
  timings_ = timings;
}

auto PushChannel::of(PsUser& user) noexcept -> PushChannel& {
  return PsUser::Core::of(user).push_channel();
}

auto PushChannel::subscribe(PsUser& user,
                            platform::WebSocketProvider& websocket,
                            Listener& listener)
    -> Expected<Subscription, Refusal> {
  return of(user).add(user, websocket, listener);
}

auto PushChannel::add(PsUser& user, platform::WebSocketProvider& websocket,
                      Listener& listener) -> Expected<Subscription, Refusal> {
  const platform::Lock held{membership_};
  const bool first = !thread_.joinable();
  std::uint64_t id = 0;
  {
    const platform::Lock lock{mutex_};
    if (!first && websocket_ != &websocket)
      return unexpected(Refusal::other_provider);
    if (first) {
      websocket_ = &websocket;
      stage_ = push_channel::Stage::connecting;
      openings_ = 0;
      arrivals_ = 0;
    } else if (stage_ == push_channel::Stage::resting) {
      ++arrivals_;
    }
    id = next_id_++;
    Place place{.id = id, .listener = &listener};
    if (stage_ == push_channel::Stage::open) {
      place.told_open = openings_;
      listener.on_news(News{News::Kind::opened, std::nullopt});
    }
    places_.push_back(place);
  }
  ready_.notify_all();
  if (first) {
    auto started = platform::Thread::start(
        threading_, "psn push", platform::ThreadRole::unspecified,
        [this, &user, &websocket](platform::StopToken stop) {
          run(user, websocket, stop);
        });
    if (!started) {
      const platform::Lock lock{mutex_};
      places_.clear();
      websocket_ = nullptr;
      stage_ = push_channel::Stage::closed;
      return unexpected(Refusal::no_thread);
    }
    thread_ = std::move(started).value();
  }
  return Subscription{*this, id};
}

void PushChannel::remove(std::uint64_t id) noexcept {
  const platform::Lock held{membership_};
  bool last = false;
  {
    const platform::Lock lock{mutex_};
    std::erase_if(places_, [id](const Place& place) { return place.id == id; });
    last = places_.empty();
  }
  if (!last || !thread_.joinable()) return;
  static_cast<void>(thread_.request_stop());
  ready_.notify_all();
  static_cast<void>(thread_.join());
  thread_ = platform::Thread{};
  const platform::Lock lock{mutex_};
  websocket_ = nullptr;
}

void PushChannel::run(PsUser& user, platform::WebSocketProvider& websocket,
                      const platform::StopToken& stop) {
  push_channel::Timings timings;
  {
    const platform::Lock lock{mutex_};
    timings = timings_;
  }
  push_channel::PushChannelLifecycle machine{timings};
  std::unique_ptr<platform::WebSocketConnection> connection;
  while (machine.stage() != push_channel::Stage::closed) {
    for (auto effects = machine.take_effects(); !effects.empty();
         effects = machine.take_effects())
      for (const auto& effect : effects)
        carry_out(effect, machine, connection, user, websocket, stop);
    if (machine.stage() != push_channel::Stage::open) continue;
    if (stop.stop_requested()) {
      static_cast<void>(machine.process(push_channel::Unwanted{}));
      continue;
    }
    auto message = connection->receive(stop);
    if (message) {
      deliver(psn::rest::Notification::parse(message.value().payload.bytes()));
      continue;
    }
    if (stop.stop_requested()) {
      static_cast<void>(machine.process(push_channel::Unwanted{}));
      continue;
    }
    project(push_channel::Stage::resting);
    note("[PUSH] connection dropped, error " +
         std::to_string(static_cast<int>(message.error())));
    static_cast<void>(connection->close());
    connection.reset();
    const auto up_for = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::microseconds{
            static_cast<std::int64_t>(clock_.now_microseconds() - opened_at_)});
    static_cast<void>(machine.process(
        push_channel::Dropped{machine.context().attempt, up_for}));
  }
  project(push_channel::Stage::closed);
  note("[PUSH] closed");
}

void PushChannel::carry_out(
    const push_channel::Effect& effect,
    push_channel::PushChannelLifecycle& machine,
    std::unique_ptr<platform::WebSocketConnection>& connection, PsUser& user,
    platform::WebSocketProvider& websocket,
    const platform::StopToken& stop) {
  std::visit(
      [&](const auto& step) {
        using Step = std::decay_t<decltype(step)>;
        if constexpr (std::is_same_v<Step, push_channel::Connect>) {
          {
            const platform::Lock lock{mutex_};
            stage_ = push_channel::Stage::connecting;
            arrivals_ = 0;
          }
          auto opened = open(user, websocket, stop);
          if (!opened) {
            static_cast<void>(machine.process(
                push_channel::OpenFailed{step.attempt, opened.error()}));
            return;
          }
          connection = std::move(opened).value();
          opened_at_ = clock_.now_microseconds();
          note("[PUSH] connected");
          static_cast<void>(
              machine.process(push_channel::Opened{step.attempt}));
        } else if constexpr (std::is_same_v<Step, push_channel::Announce>) {
          announce(step);
        } else if constexpr (std::is_same_v<Step, push_channel::Rest>) {
          rest_out(step, machine, stop);
        } else {
          project(push_channel::Stage::closing);
          if (connection) static_cast<void>(connection->close());
          connection.reset();
          static_cast<void>(
              machine.process(push_channel::Closed{step.attempt}));
        }
      },
      effect);
}

auto PushChannel::open(PsUser& user, platform::WebSocketProvider& websocket,
                       const platform::StopToken& stop)
    -> Expected<std::unique_ptr<platform::WebSocketConnection>, Unanswered> {
  using Reason = Unanswered::Reason;
  if (stop.stop_requested()) return unexpected(Unanswered::cancelled());
  net::http::Client http{http_, clock_, stop, log_};
  auto server = AuthorisedRequest{PsUser::Core::of(user)}.push_server(http);
  if (!server) return unexpected(server.error());
  auto channel = psn::rest::PushChannelRequest::create(
      server.value().token, server.value().fqdn, psn::rest::PushApp::mobile);
  if (!channel) return unexpected(Unanswered{Reason::unavailable});
  auto connection = websocket.connect(channel.value().request(), stop);
  if (!connection) {
    if (connection.error() == platform::WebSocketError::cancelled)
      return unexpected(Unanswered::cancelled());
    const auto& failure = connection.error();
    note("[PUSH] channel to " + server.value().fqdn + " failed: " +
         std::string{websocket_failure(failure.reason())} + ", HTTP " +
         std::to_string(failure.http_status()) +
         (failure.detail().empty() ? std::string{}
                                   : ", " + std::string{failure.detail()}));
    return unexpected(Unanswered{Reason::unavailable, failure.http_status()});
  }
  return std::move(connection.value());
}

void PushChannel::rest_out(const push_channel::Rest& rest,
                           push_channel::PushChannelLifecycle& machine,
                           const platform::StopToken& stop) {
  const auto ends =
      clock_.now_microseconds() +
      static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::microseconds>(rest.pause)
              .count());
  while (machine.stage() == push_channel::Stage::resting) {
    const auto current = clock_.now_microseconds();
    bool arrived = false;
    if (current < ends) {
      platform::Lock lock{mutex_};
      arrived = ready_.wait_for(lock, std::chrono::microseconds{ends - current},
                                stop, [this] { return arrivals_ > 0; });
      arrivals_ = 0;
    }
    if (stop.stop_requested()) {
      static_cast<void>(machine.process(push_channel::Unwanted{}));
      return;
    }
    if (!arrived) {
      static_cast<void>(machine.process(push_channel::RestOver{rest.attempt}));
      return;
    }
    static_cast<void>(machine.process(push_channel::Wanted{}));
  }
}

void PushChannel::announce(const push_channel::Announce& told) {
  const platform::Lock lock{mutex_};
  if (told.news == push_channel::News::opened) {
    stage_ = push_channel::Stage::open;
    ++openings_;
    for (auto& place : places_) {
      if (place.told_open == openings_) continue;
      const auto kind = place.told_open == 0 && !place.missed
                            ? News::Kind::opened
                            : News::Kind::reopened;
      place.told_open = openings_;
      place.missed = false;
      place.listener->on_news(News{kind, std::nullopt});
    }
    return;
  }
  stage_ = push_channel::Stage::resting;
  if (told.news == push_channel::News::open_failed) {
    if (!told.why || !told.why->is_cancelled())
      note("[PUSH] could not connect, HTTP " +
           std::to_string(told.why ? told.why->http_status : 0));
    for (auto& place : places_) {
      place.missed = true;
      place.listener->on_news(News{News::Kind::open_failed, told.why});
    }
    return;
  }
  for (auto& place : places_) {
    place.missed = true;
    place.listener->on_news(News{News::Kind::dropped, std::nullopt});
  }
}

void PushChannel::deliver(const psn::rest::Notification& push) {
  const platform::Lock lock{mutex_};
  for (const auto& place : places_) place.listener->on_push(push);
}

void PushChannel::project(push_channel::Stage stage) {
  const platform::Lock lock{mutex_};
  stage_ = stage;
}

auto PushChannel::websocket_failure(platform::WebSocketError error) noexcept
    -> std::string_view {
  using E = platform::WebSocketError;
  switch (error) {
    case E::cancelled:
      return "cancelled";
    case E::timed_out:
      return "timed out";
    case E::invalid_url:
      return "invalid url";
    case E::tls_trust_failed:
      return "tls trust failed";
    case E::proxy_failed:
      return "proxy failed";
    case E::disconnected:
      return "disconnected";
    case E::protocol_error:
      return "protocol error";
    case E::message_too_large:
      return "message too large";
    case E::unsupported:
      return "websocket unsupported";
    case E::backend_failure:
      return "backend failure";
  }
  return "unknown";
}

void PushChannel::note(const std::string& text) const {
  if (log_ == nullptr) return;
  log_->write({platform::LogSeverity::info, text});
}

}  // namespace libchiaking::users
