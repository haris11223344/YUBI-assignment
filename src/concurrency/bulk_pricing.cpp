#include "concurrency/bulk_pricing.hpp"

#include <algorithm>

namespace yubi::concurrency {

namespace {

using yubi::market_data::MarketDataError;
using yubi::market_data::MissingMarketDataError;
using yubi::market_data::StaleMarketDataError;
using yubi::pricing::BondPricer;
using yubi::pricing::InvalidBondTermSheetError;
using yubi::pricing::PricingError;

}  // namespace

BulkJobHandle::BulkJobHandle(std::string job_id,
                             std::string idempotency_key,
                             std::size_t total_items,
                             std::shared_ptr<CancellationToken> token)
    : job_id_(std::move(job_id)),
      idempotency_key_(std::move(idempotency_key)),
      total_items_(total_items),
      token_(std::move(token)),
      start_time_(std::chrono::steady_clock::now()),
      slots_(total_items) {}

bool BulkJobHandle::is_done() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return finalized_result_.has_value();
}

void BulkJobHandle::cancel() noexcept {
    if (token_) {
        token_->cancel();
    }
}

void BulkJobHandle::mark_running() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!finalized_result_.has_value() && status_ == BulkJobStatus::Queued) {
        status_ = BulkJobStatus::Running;
    }
}

void BulkJobHandle::record_item(std::size_t idx, ItemSlot slot) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (idx < slots_.size()) {
        slots_[idx] = std::move(slot);
    }
}

void BulkJobHandle::complete_chunk(bool timed_out_or_cancelled) {
    std::vector<std::function<void(const BulkJobResult&)>> cbs_to_run;
    BulkJobResult final_copy;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (timed_out_or_cancelled) {
            had_timeout_or_cancel_ = true;
        }
        if (pending_chunks_ > 0) {
            --pending_chunks_;
        }
        if (pending_chunks_ > 0 || finalized_result_.has_value()) {
            return;
        }

        BulkJobResult res;
        res.job_id = job_id_;
        res.idempotency_key = idempotency_key_;
        res.total_items = total_items_;

        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].ok && slots_[i].result.has_value()) {
                res.succeeded.push_back(*slots_[i].result);
            } else if (slots_[i].error.has_value()) {
                res.failed.push_back(*slots_[i].error);
            } else {
                res.failed.push_back(BulkItemError{
                    .index = i,
                    .bond_id = "",
                    .error_code = had_timeout_or_cancel_ ? "TIMED_OUT" : "NOT_PROCESSED",
                    .message = had_timeout_or_cancel_
                                   ? "Item skipped due to request timeout or cancellation"
                                   : "Item was not executed",
                });
            }
        }

        res.succeeded_count = res.succeeded.size();
        res.failed_count = res.failed.size();
        const auto elapsed = std::chrono::steady_clock::now() - start_time_;
        res.elapsed_micros = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());

        if (had_timeout_or_cancel_ && res.succeeded_count == 0) {
            res.status = BulkJobStatus::TimedOut;
        } else if (res.failed_count == 0) {
            res.status = BulkJobStatus::Completed;
        } else if (res.succeeded_count > 0) {
            res.status = BulkJobStatus::PartiallyCompleted;
        } else {
            res.status = BulkJobStatus::Failed;
        }

        status_ = res.status;
        finalized_result_ = res;
        final_copy = res;
        cbs_to_run.swap(callbacks_);
    }

    cv_.notify_all();
    for (const auto& cb : cbs_to_run) {
        if (cb) {
            cb(final_copy);
        }
    }
}

void BulkJobHandle::force_fail(const std::string& error_code, const std::string& message) {
    std::vector<std::function<void(const BulkJobResult&)>> cbs_to_run;
    BulkJobResult final_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finalized_result_.has_value()) {
            return;
        }
        pending_chunks_ = 0;
        BulkJobResult res;
        res.job_id = job_id_;
        res.idempotency_key = idempotency_key_;
        res.total_items = total_items_;
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].ok && slots_[i].result.has_value()) {
                res.succeeded.push_back(*slots_[i].result);
            } else if (slots_[i].error.has_value()) {
                res.failed.push_back(*slots_[i].error);
            } else {
                res.failed.push_back(BulkItemError{
                    .index = i,
                    .bond_id = "",
                    .error_code = error_code,
                    .message = message,
                });
            }
        }
        res.succeeded_count = res.succeeded.size();
        res.failed_count = res.failed.size();
        const auto elapsed = std::chrono::steady_clock::now() - start_time_;
        res.elapsed_micros = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
        res.status = BulkJobStatus::Failed;
        status_ = res.status;
        finalized_result_ = res;
        final_copy = res;
        cbs_to_run.swap(callbacks_);
    }
    cv_.notify_all();
    for (const auto& cb : cbs_to_run) {
        if (cb) {
            cb(final_copy);
        }
    }
}

BulkJobResult BulkJobHandle::wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this]() { return finalized_result_.has_value(); });
    return *finalized_result_;
}

BulkJobResult BulkJobHandle::wait_for(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!cv_.wait_for(lock, timeout, [this]() { return finalized_result_.has_value(); })) {
        lock.unlock();
        cancel();
        std::unique_lock<std::mutex> relock(mutex_);
        cv_.wait_for(relock, std::chrono::milliseconds(200),
                     [this]() { return finalized_result_.has_value(); });
        if (finalized_result_.has_value()) {
            return *finalized_result_;
        }
        // Build live snapshot if a running worker has not yet wound down.
        BulkJobResult partial;
        partial.job_id = job_id_;
        partial.idempotency_key = idempotency_key_;
        partial.status = BulkJobStatus::TimedOut;
        partial.total_items = total_items_;
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].ok && slots_[i].result.has_value()) {
                partial.succeeded.push_back(*slots_[i].result);
            } else if (slots_[i].error.has_value()) {
                partial.failed.push_back(*slots_[i].error);
            } else {
                partial.failed.push_back(BulkItemError{
                    .index = i,
                    .bond_id = "",
                    .error_code = "TIMED_OUT",
                    .message = "Job exceeded wait timeout",
                });
            }
        }
        partial.succeeded_count = partial.succeeded.size();
        partial.failed_count = partial.failed.size();
        const auto elapsed = std::chrono::steady_clock::now() - start_time_;
        partial.elapsed_micros = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
        return partial;
    }
    return *finalized_result_;
}

BulkJobResult BulkJobHandle::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finalized_result_.has_value()) {
        return *finalized_result_;
    }
    BulkJobResult snap;
    snap.job_id = job_id_;
    snap.idempotency_key = idempotency_key_;
    snap.status = status_;
    snap.total_items = total_items_;
    for (const auto& slot : slots_) {
        if (slot.ok && slot.result.has_value()) {
            snap.succeeded.push_back(*slot.result);
        } else if (slot.error.has_value()) {
            snap.failed.push_back(*slot.error);
        }
    }
    snap.succeeded_count = snap.succeeded.size();
    snap.failed_count = snap.failed.size();
    const auto elapsed = std::chrono::steady_clock::now() - start_time_;
    snap.elapsed_micros = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
    return snap;
}

void BulkJobHandle::on_complete(std::function<void(const BulkJobResult&)> cb) {
    if (!cb) {
        return;
    }
    std::optional<BulkJobResult> ready;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finalized_result_.has_value()) {
            ready = *finalized_result_;
        } else {
            callbacks_.push_back(std::move(cb));
            return;
        }
    }
    cb(*ready);
}

BulkPricingCoordinator::BulkPricingCoordinator(BoundedWorkerPool& pool,
                                               BulkPricingLimits limits)
    : pool_(pool), limits_(limits) {
    if (limits_.max_items_per_request == 0 || limits_.batch_size == 0) {
        throw std::invalid_argument("BulkPricingLimits requires positive limits and batch_size");
    }
}

std::shared_ptr<BulkJobHandle> BulkPricingCoordinator::submit(BulkPricingRequest request) {
    if (request.items.empty()) {
        throw ResourceLimitExceededError("Bulk pricing request must contain at least one item");
    }
    if (request.items.size() > limits_.max_items_per_request) {
        throw ResourceLimitExceededError("Bulk pricing request exceeds max_items_per_request");
    }

    // In-process idempotency check: reuse existing job handle when idempotency_key matches.
    if (!request.idempotency_key.empty()) {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = jobs_by_idempotency_.find(request.idempotency_key);
        if (it != jobs_by_idempotency_.end()) {
            return it->second;
        }
    }

    const std::string job_id =
        request.job_id.empty()
            ? ("bulk-" + std::to_string(seq_.fetch_add(1, std::memory_order_relaxed) + 1))
            : request.job_id;

    const auto timeout = request.timeout.value_or(limits_.default_timeout);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto token = std::make_shared<CancellationToken>(deadline);

    auto handle = std::make_shared<BulkJobHandle>(
        job_id, request.idempotency_key, request.items.size(), token);

    const std::size_t chunk_size = limits_.batch_size;
    const std::size_t num_chunks = (request.items.size() + chunk_size - 1) / chunk_size;
    {
        std::lock_guard<std::mutex> lock(handle->mutex_);
        handle->pending_chunks_ = num_chunks;
    }

    auto shared_req = std::make_shared<const BulkPricingRequest>(std::move(request));

    std::size_t submitted_chunks = 0;
    for (std::size_t c = 0; c < num_chunks; ++c) {
        const std::size_t begin_idx = c * chunk_size;
        const std::size_t end_idx = std::min(begin_idx + chunk_size, shared_req->items.size());

        const SubmitStatus st = pool_.try_submit(
            [handle, shared_req, token, begin_idx, end_idx]() {
                handle->mark_running();
                bool expired = false;

                for (std::size_t i = begin_idx; i < end_idx; ++i) {
                    if (token->is_cancelled_or_expired()) {
                        expired = true;
                        handle->record_item(
                            i,
                            BulkJobHandle::ItemSlot{
                                .ok = false,
                                .result = std::nullopt,
                                .error =
                                    BulkItemError{
                                        .index = i,
                                        .bond_id = shared_req->items[i].bond.id,
                                        .error_code = "TIMED_OUT",
                                        .message = "Request deadline exceeded or cancelled",
                                    },
                            });
                        continue;
                    }

                    const auto& item = shared_req->items[i];
                    BulkJobHandle::ItemSlot slot;
                    try {
                        if (item.override_discount_rate.has_value()) {
                            const std::string snap_id =
                                shared_req->snapshot ? shared_req->snapshot->snapshot_id()
                                                     : "DIRECT_RATE";
                            const uint64_t snap_ver =
                                shared_req->snapshot ? shared_req->snapshot->version() : 1;
                            if (shared_req->snapshot &&
                                shared_req->evaluation_epoch_seconds.has_value()) {
                                shared_req->snapshot->validate_freshness(
                                    *shared_req->evaluation_epoch_seconds);
                            }
                            slot.result = BondPricer::price_with_rate(
                                item.bond, item.pricing_date, *item.override_discount_rate,
                                snap_id, snap_ver, shared_req->calendar, shared_req->rounding);
                        } else {
                            slot.result = BondPricer::price_with_snapshot(
                                item.bond, item.pricing_date, shared_req->snapshot,
                                item.rate_or_curve_id, item.use_curve,
                                shared_req->evaluation_epoch_seconds, shared_req->calendar,
                                shared_req->rounding);
                        }
                        slot.ok = true;
                    } catch (const InvalidBondTermSheetError& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "INVALID_TERM_SHEET", ex.what()};
                    } catch (const StaleMarketDataError& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "STALE_MARKET_DATA", ex.what()};
                    } catch (const MissingMarketDataError& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "MISSING_MARKET_DATA", ex.what()};
                    } catch (const MarketDataError& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "INVALID_MARKET_DATA", ex.what()};
                    } catch (const PricingError& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "PRICING_ERROR", ex.what()};
                    } catch (const std::exception& ex) {
                        slot.error = BulkItemError{
                            i, item.bond.id, "VALIDATION_OR_CALC_ERROR", ex.what()};
                    }
                    handle->record_item(i, std::move(slot));
                }

                handle->complete_chunk(expired);
            },
            token,
            [handle]() { handle->complete_chunk(true); });

        if (st != SubmitStatus::Accepted) {
            token->cancel();
            const std::size_t unsubmitted = num_chunks - submitted_chunks;
            for (std::size_t r = 0; r < unsubmitted; ++r) {
                handle->complete_chunk(true);
            }
            if (st == SubmitStatus::QueueFull) {
                throw PoolRejectedError("Worker pool queue is full; apply backpressure");
            }
            throw PoolRejectedError("Worker pool is shutting down");
        }
        ++submitted_chunks;
    }

    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        if (!shared_req->idempotency_key.empty()) {
            auto [it, inserted] =
                jobs_by_idempotency_.emplace(shared_req->idempotency_key, handle);
            if (!inserted) {
                // Another thread raced on the same idempotency_key: cancel redundant work and return canonical handle.
                token->cancel();
                return it->second;
            }
        }
        jobs_by_id_[job_id] = handle;
        insertion_order_.push_back(job_id);
        while (insertion_order_.size() > limits_.max_retained_jobs) {
            const std::string& oldest = insertion_order_.front();
            auto old_it = jobs_by_id_.find(oldest);
            if (old_it != jobs_by_id_.end()) {
                if (!old_it->second->idempotency_key().empty()) {
                    jobs_by_idempotency_.erase(old_it->second->idempotency_key());
                }
                jobs_by_id_.erase(old_it);
            }
            insertion_order_.pop_front();
        }
    }

    return handle;
}

BulkJobResult BulkPricingCoordinator::price_bulk_sync(BulkPricingRequest request) {
    const auto timeout = request.timeout.value_or(limits_.default_timeout);
    auto handle = submit(std::move(request));
    return handle->wait_for(timeout);
}

std::shared_ptr<BulkJobHandle> BulkPricingCoordinator::find_job(const std::string& job_id) const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    auto it = jobs_by_id_.find(job_id);
    return (it == jobs_by_id_.end()) ? nullptr : it->second;
}

}  // namespace yubi::concurrency
