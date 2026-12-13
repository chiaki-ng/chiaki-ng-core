#include "src/core/net/protocol/remote_play/stream/video_reorder_queue.hpp"

#include "src/core/utils/numeric/sequence_number.hpp"

#include <utility>

namespace libchiaking::net::protocol::remote_play {

void VideoReorderQueue::push(takion::AvPacketValues unit, std::uint64_t now_us,
                             std::vector<takion::AvPacketValues>& ready) {
  const auto sequence = unit.packet_index;
  if (!initialized_) {
    begin_ = static_cast<std::uint16_t>(sequence - unit.unit_index);
    count_ = 0;
    head_wait_start_us_.reset();
    head_wait_sequence_ = begin_;
    initialized_ = true;
  }
  const auto distance =
      static_cast<std::size_t>(static_cast<std::uint16_t>(sequence - begin_)) +
      1U;
  if (distance > capacity && numeric::SequenceNumber{sequence}.is_newer_than(
                                 numeric::SequenceNumber{begin_})) {
    for (auto excess = distance - capacity; excess != 0 && count_ != 0;
         --excess) {
      if (auto& held = slot(begin_)) {
        release(held, ready);
      } else {
        ++skipped_;
      }
      ++begin_;
      --count_;
    }
    if (count_ == 0) {
      skipped_ += static_cast<std::uint16_t>(sequence - begin_);
      begin_ = sequence;
    }
    head_wait_start_us_.reset();
  }
  insert(sequence, std::move(unit), ready);
  flush(now_us, ready);
}

void VideoReorderQueue::flush(std::uint64_t now_us,
                              std::vector<takion::AvPacketValues>& ready) {
  bool progressed = true;
  while (progressed) {
    progressed = false;
    while (count_ != 0 && slot(begin_)) {
      release(slot(begin_), ready);
      ++begin_;
      --count_;
      progressed = true;
    }
    if (progressed) head_wait_start_us_.reset();
    if (count_ == 0) break;
    if (gap_needless()) {
      skip_gap();
      progressed = true;
      continue;
    }
    if (head_wait_start_us_ && begin_ != head_wait_sequence_) {
      if (numeric::SequenceNumber{begin_}.is_newer_than(
              numeric::SequenceNumber{head_wait_sequence_})) {
        head_wait_sequence_ = begin_;
      } else {
        head_wait_start_us_ = now_us;
        head_wait_sequence_ = begin_;
        break;
      }
    }
    if (!head_wait_start_us_) {
      head_wait_start_us_ = now_us;
      head_wait_sequence_ = begin_;
      break;
    }
    if (now_us < *head_wait_start_us_ ||
        now_us - *head_wait_start_us_ <= head_timeout_us)
      break;
    skip_gap();
    progressed = true;
  }
}

void VideoReorderQueue::release(std::optional<takion::AvPacketValues>& held,
                                std::vector<takion::AvPacketValues>& ready) {
  if (released_ && released_->frame_index == held->frame_index) {
    ++released_->released;
  } else {
    released_ = ReleasedFrame{
        held->frame_index,
        static_cast<std::uint16_t>(held->packet_index - held->unit_index),
        held->units_in_frame_total, held->units_in_frame_fec, 1};
  }
  ready.push_back(std::move(*held));
  held.reset();
}

void VideoReorderQueue::skip_gap() noexcept {
  std::size_t skipped = 0;
  while (skipped < count_ &&
         !slot(static_cast<std::uint16_t>(begin_ + skipped)))
    ++skipped;
  begin_ = static_cast<std::uint16_t>(begin_ + skipped);
  count_ -= skipped;
  skipped_ += skipped;
  head_wait_start_us_.reset();
}

auto VideoReorderQueue::counts_known(std::uint16_t total,
                                     std::uint16_t fec) noexcept -> bool {
  return total != 0 && fec < total;
}

auto VideoReorderQueue::gap_needless() const noexcept -> bool {
  std::size_t gap = 0;
  while (gap < count_ && !slot(static_cast<std::uint16_t>(begin_ + gap)))
    ++gap;
  if (gap == 0 || gap >= count_) return false;
  const auto& next = *slot(static_cast<std::uint16_t>(begin_ + gap));
  if (!counts_known(next.units_in_frame_total, next.units_in_frame_fec))
    return false;
  const auto next_start =
      static_cast<std::uint16_t>(next.packet_index - next.unit_index);
  if (static_cast<std::uint16_t>(begin_ - next_start) < next.unit_index)
    return rebuildable(next);
  if (!released_ || !counts_known(released_->total, released_->fec) ||
      static_cast<std::uint16_t>(released_->start + released_->total) !=
          next_start ||
      released_->released <
          static_cast<std::size_t>(released_->total - released_->fec))
    return false;
  return next.unit_index == 0 || rebuildable(next);
}

auto VideoReorderQueue::rebuildable(
    const takion::AvPacketValues& held) const noexcept -> bool {
  std::size_t units =
      released_ && released_->frame_index == held.frame_index
          ? released_->released
          : 0;
  for (std::size_t offset = 0; offset < count_; ++offset) {
    const auto& entry = slot(static_cast<std::uint16_t>(begin_ + offset));
    if (entry && entry->frame_index == held.frame_index) ++units;
  }
  return units >= static_cast<std::size_t>(held.units_in_frame_total -
                                            held.units_in_frame_fec);
}

auto VideoReorderQueue::waiting() const noexcept -> bool { return count_ != 0; }

auto VideoReorderQueue::next_deadline_us() const noexcept
    -> std::optional<std::uint64_t> {
  if (count_ == 0 || !head_wait_start_us_) return std::nullopt;
  return *head_wait_start_us_ + head_timeout_us + 1;
}

void VideoReorderQueue::reset() noexcept {
  for (auto& entry : slots_) entry.reset();
  initialized_ = false;
  begin_ = 0;
  count_ = 0;
  head_wait_start_us_.reset();
  head_wait_sequence_ = 0;
  released_.reset();
}

auto VideoReorderQueue::slot(std::uint16_t sequence) noexcept
    -> std::optional<takion::AvPacketValues>& {
  return slots_[sequence % capacity];
}

auto VideoReorderQueue::slot(std::uint16_t sequence) const noexcept
    -> const std::optional<takion::AvPacketValues>& {
  return slots_[sequence % capacity];
}

void VideoReorderQueue::insert(std::uint16_t sequence,
                               takion::AvPacketValues unit,
                               std::vector<takion::AvPacketValues>& ready) {
  const auto end = static_cast<std::uint16_t>(begin_ + count_);
  const auto offset = static_cast<std::uint16_t>(sequence - begin_);
  if (offset < count_) {
    if (slot(sequence)) {
      ++dropped_;
      return;
    }
    slot(sequence) = std::move(unit);
    return;
  }
  if (numeric::SequenceNumber{begin_}.is_newer_than(
          numeric::SequenceNumber{sequence})) {
    ready.push_back(std::move(unit));
    return;
  }
  if (sequence != end && !numeric::SequenceNumber{sequence}.is_newer_than(
                             numeric::SequenceNumber{end})) {
    if (count_ != 0) {
      ++dropped_;
      return;
    }
    begin_ = sequence;
  }
  const auto new_count =
      static_cast<std::size_t>(static_cast<std::uint16_t>(sequence - begin_)) +
      1U;
  for (auto index = count_; index < new_count; ++index)
    slot(static_cast<std::uint16_t>(begin_ + index)).reset();
  count_ = new_count;
  slot(sequence) = std::move(unit);
}

}  // namespace libchiaking::net::protocol::remote_play
