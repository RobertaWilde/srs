//
// Copyright (c) 2013-2026 The SRS Authors
//
// SPDX-License-Identifier: MIT
//

#include <srs_app_bitrate_switch.hpp>

#include <algorithm>
#include <stdlib.h>

#include <srs_app_config.hpp>
#include <srs_core_autofree.hpp>
#include <srs_kernel_error.hpp>
#include <srs_kernel_packet.hpp>
#include <srs_kernel_utility.hpp>
#include <srs_protocol_utility.hpp>

SrsBitrateSwitchManager *_srs_bitrate_switches = NULL;

const char *srs_bitrate_switch_code_str(SrsBitrateSwitchCode code)
{
    switch (code) {
    case SrsBitrateSwitchOK:
        return "ok";
    case SrsBitrateSwitchNoKeyframe:
        return "no_keyframe";
    case SrsBitrateSwitchNotReady:
        return "not_ready";
    case SrsBitrateSwitchTooFrequent:
        return "too_frequent";
    case SrsBitrateSwitchAudioRollback:
        return "audio_rollback";
    case SrsBitrateSwitchUnknownTier:
        return "unknown_tier";
    case SrsBitrateSwitchNoPlan:
        return "no_plan";
    }

    return "unknown";
}

static std::string srs_bitrate_switch_pending_key(std::string group, std::string tier)
{
    return group + "\n" + tier;
}

static bool srs_bitrate_switch_point_less(SrsBitrateSwitchPoint *a, SrsBitrateSwitchPoint *b)
{
    if (a->switch_point_ms_ != b->switch_point_ms_) {
        return a->switch_point_ms_ < b->switch_point_ms_;
    }

    return a->tier_ < b->tier_;
}

SrsBitrateSwitchStats::SrsBitrateSwitchStats()
{
    attempts_ = 0;
    prepared_ = 0;
    executed_ = 0;
    succeeded_ = 0;
    failed_ = 0;
    no_keyframe_ = 0;
    not_ready_ = 0;
    too_frequent_ = 0;
    audio_rollback_ = 0;
    unknown_tier_ = 0;
    no_plan_ = 0;
    total_buffer_ms_ = 0;
    max_buffer_ms_ = 0;
    total_audio_fill_ms_ = 0;
    total_latency_ms_ = 0;
    max_latency_ms_ = 0;
}

SrsBitrateSwitchStats::~SrsBitrateSwitchStats()
{
}

int64_t SrsBitrateSwitchStats::success_rate_percent()
{
    int64_t total = succeeded_ + failed_;
    if (total <= 0) {
        return 0;
    }

    return succeeded_ * 100 / total;
}

int64_t SrsBitrateSwitchStats::average_buffer_ms()
{
    if (succeeded_ <= 0) {
        return 0;
    }

    return total_buffer_ms_ / succeeded_;
}

int64_t SrsBitrateSwitchStats::average_audio_fill_ms()
{
    if (succeeded_ <= 0) {
        return 0;
    }

    return total_audio_fill_ms_ / succeeded_;
}

int64_t SrsBitrateSwitchStats::average_latency_ms()
{
    if (succeeded_ <= 0) {
        return 0;
    }

    return total_latency_ms_ / succeeded_;
}

SrsBitrateSwitchPoint::SrsBitrateSwitchPoint()
{
    bitrate_ = 0;
    switch_point_ms_ = 0;
    buffer_ms_ = 0;
    audio_fill_ms_ = 0;
    play_ms_ = 0;
    prepared_at_ms_ = 0;
}

SrsBitrateSwitchPoint::~SrsBitrateSwitchPoint()
{
}

SrsBitrateTierState::SrsBitrateTierState()
{
    bitrate_ = 0;
    published_ = false;
    has_video_sh_ = false;
    has_audio_sh_ = false;
    audio_rollback_ = false;
    video_ms_ = 0;
    audio_ms_ = 0;
    keyframe_ms_ = 0;
}

SrsBitrateTierState::~SrsBitrateTierState()
{
    clear_audio();
}

void SrsBitrateTierState::clear_audio()
{
    for (int i = 0; i < (int)audio_packets_.size(); i++) {
        SrsMediaPacket *msg = audio_packets_.at(i);
        srs_freep(msg);
    }
    audio_packets_.clear();
}

SrsBitrateSwitchKey::SrsBitrateSwitchKey()
{
    switch_point_ms_ = 0;
}

SrsBitrateSwitchKey::SrsBitrateSwitchKey(std::string stream, std::string tier, int64_t switch_point_ms)
{
    stream_ = stream;
    tier_ = tier;
    switch_point_ms_ = switch_point_ms;
}

SrsBitrateSwitchKey::~SrsBitrateSwitchKey()
{
}

bool SrsBitrateSwitchKey::operator<(const SrsBitrateSwitchKey &r) const
{
    if (stream_ != r.stream_) {
        return stream_ < r.stream_;
    }
    if (tier_ != r.tier_) {
        return tier_ < r.tier_;
    }

    return switch_point_ms_ < r.switch_point_ms_;
}

SrsBitrateSwitchManager::SrsBitrateSwitchManager()
{
    prebuffer_ms_ = 200;
    min_interval_ms_ = 500;
    audio_fill_ms_ = 500;
}

SrsBitrateSwitchManager::~SrsBitrateSwitchManager()
{
    std::map<std::string, std::map<std::string, SrsBitrateTierState *> >::iterator git;
    for (git = tiers_.begin(); git != tiers_.end(); ++git) {
        std::map<std::string, SrsBitrateTierState *> &tiers = git->second;

        std::map<std::string, SrsBitrateTierState *>::iterator it;
        for (it = tiers.begin(); it != tiers.end(); ++it) {
            SrsBitrateTierState *tier = it->second;
            srs_freep(tier);
        }
    }
    tiers_.clear();
    stream_index_.clear();

    std::map<SrsBitrateSwitchKey, SrsBitrateSwitchPoint *>::iterator pit;
    for (pit = switch_points_.begin(); pit != switch_points_.end(); ++pit) {
        SrsBitrateSwitchPoint *point = pit->second;
        srs_freep(point);
    }
    switch_points_.clear();
    pending_.clear();

    std::map<std::string, SrsBitrateSwitchStats *>::iterator sit;
    for (sit = stats_.begin(); sit != stats_.end(); ++sit) {
        SrsBitrateSwitchStats *stats = sit->second;
        srs_freep(stats);
    }
    stats_.clear();
    active_tiers_.clear();
    last_switch_ms_.clear();
    sources_.clear();
}

SrsBitrateSwitchStats *SrsBitrateSwitchManager::ensure_stats(std::string group)
{
    std::map<std::string, SrsBitrateSwitchStats *>::iterator it = stats_.find(group);
    if (it != stats_.end()) {
        SrsBitrateSwitchStats *stats = it->second;
        return stats;
    }

    SrsBitrateSwitchStats *stats = new SrsBitrateSwitchStats();
    stats_[group] = stats;
    return stats;
}

SrsBitrateSwitchCode SrsBitrateSwitchManager::reject(std::string group, SrsBitrateSwitchCode code, SrsBitrateSwitchPoint **point)
{
    if (point) {
        *point = NULL;
    }

    SrsBitrateSwitchStats *stats = ensure_stats(group);
    stats->failed_++;

    switch (code) {
    case SrsBitrateSwitchNoKeyframe:
        stats->no_keyframe_++;
        break;
    case SrsBitrateSwitchNotReady:
        stats->not_ready_++;
        break;
    case SrsBitrateSwitchTooFrequent:
        stats->too_frequent_++;
        break;
    case SrsBitrateSwitchAudioRollback:
        stats->audio_rollback_++;
        break;
    case SrsBitrateSwitchUnknownTier:
        stats->unknown_tier_++;
        break;
    case SrsBitrateSwitchNoPlan:
        stats->no_plan_++;
        break;
    case SrsBitrateSwitchOK:
        break;
    }

    return code;
}

void SrsBitrateSwitchManager::configure(std::string group, std::string tier, std::string stream, int bitrate)
{
    ensure_stats(group);

    SrsBitrateTierState *state = NULL;

    std::map<std::string, std::map<std::string, SrsBitrateTierState *> >::iterator git = tiers_.find(group);
    if (git != tiers_.end()) {
        std::map<std::string, SrsBitrateTierState *>::iterator it = git->second.find(tier);
        if (it != git->second.end()) {
            state = it->second;
        }
    }

    if (!state) {
        state = new SrsBitrateTierState();
        state->group_ = group;
        state->tier_ = tier;
        tiers_[group][tier] = state;
    } else if (state->stream_ != stream) {
        stream_index_.erase(state->stream_);
    }

    state->stream_ = stream;
    state->bitrate_ = bitrate;
    stream_index_[stream] = state;
}

srs_error_t SrsBitrateSwitchManager::configure(SrsConfig *config)
{
    srs_error_t err = srs_success;

    if (!config) {
        return err;
    }

    std::vector<SrsConfDirective *> vhosts;
    config->get_vhosts(vhosts);

    for (int i = 0; i < (int)vhosts.size(); i++) {
        SrsConfDirective *vhost = vhosts.at(i);
        SrsConfDirective *bs = vhost->get("bitrate_switch");
        if (!bs) {
            continue;
        }

        SrsConfDirective *enabled = bs->get("enabled");
        if (enabled && enabled->arg0() == "off") {
            continue;
        }

        std::string vhost_name = vhost->arg0();

        std::string app = "live";
        SrsConfDirective *app_conf = bs->get("app");
        if (app_conf) {
            app = app_conf->arg0();
        }

        std::string group_stream;
        SrsConfDirective *stream_conf = bs->get("stream");
        if (stream_conf) {
            group_stream = stream_conf->arg0();
        }
        if (group_stream.empty()) {
            continue;
        }

        int64_t prebuffer_ms = prebuffer_ms_;
        SrsConfDirective *prebuffer = bs->get("prebuffer");
        if (prebuffer) {
            prebuffer_ms = ::atoi(prebuffer->arg0().c_str());
        }

        int64_t min_interval_ms = min_interval_ms_;
        SrsConfDirective *min_interval = bs->get("min_interval");
        if (min_interval) {
            min_interval_ms = ::atoi(min_interval->arg0().c_str());
        }

        int64_t audio_fill_ms = audio_fill_ms_;
        SrsConfDirective *audio_fill = bs->get("audio_fill");
        if (audio_fill) {
            audio_fill_ms = ::atoi(audio_fill->arg0().c_str());
        }
        set_limits(prebuffer_ms, min_interval_ms, audio_fill_ms);

        std::string group = srs_net_url_encode_sid(vhost_name, app, group_stream);

        for (int j = 0; j < (int)bs->directives_.size(); j++) {
            SrsConfDirective *tier = bs->directives_.at(j);
            if (tier->name_ != "tier") {
                continue;
            }

            std::string tier_name = tier->arg0();
            if (tier_name.empty()) {
                continue;
            }

            std::string tier_stream;
            SrsConfDirective *stream = tier->get("stream");
            if (stream) {
                tier_stream = stream->arg0();
            }
            if (tier_stream.empty()) {
                continue;
            }

            int bitrate = 0;
            SrsConfDirective *bitrate_conf = tier->get("bitrate");
            if (bitrate_conf) {
                bitrate = ::atoi(bitrate_conf->arg0().c_str());
            }

            configure(group, tier_name, srs_net_url_encode_sid(vhost_name, app, tier_stream), bitrate);
        }
    }

    return err;
}

void SrsBitrateSwitchManager::set_limits(int64_t prebuffer_ms, int64_t min_interval_ms, int64_t audio_fill_ms)
{
    prebuffer_ms_ = srs_max(0, prebuffer_ms);
    min_interval_ms_ = srs_max(0, min_interval_ms);
    audio_fill_ms_ = srs_max(0, audio_fill_ms);
}

bool SrsBitrateSwitchManager::find_group(std::string stream, std::string &group, std::string &tier)
{
    std::map<std::string, SrsBitrateTierState *>::iterator it = stream_index_.find(stream);
    if (it == stream_index_.end()) {
        return false;
    }

    SrsBitrateTierState *state = it->second;
    group = state->group_;
    tier = state->tier_;
    return true;
}

bool SrsBitrateSwitchManager::has_group(std::string group)
{
    return tiers_.find(group) != tiers_.end();
}

SrsBitrateTierState *SrsBitrateSwitchManager::find_tier(std::string group, std::string tier)
{
    std::map<std::string, std::map<std::string, SrsBitrateTierState *> >::iterator git = tiers_.find(group);
    if (git == tiers_.end()) {
        return NULL;
    }

    std::map<std::string, SrsBitrateTierState *>::iterator it = git->second.find(tier);
    if (it == git->second.end()) {
        return NULL;
    }

    return it->second;
}

void SrsBitrateSwitchManager::bind_source(std::string stream, SrsRtmpSource *source)
{
    if (!source) {
        sources_.erase(stream);
        return;
    }

    sources_[stream] = source;
}

SrsRtmpSource *SrsBitrateSwitchManager::find_source(std::string stream)
{
    std::map<std::string, SrsRtmpSource *>::iterator it = sources_.find(stream);
    if (it == sources_.end()) {
        return NULL;
    }

    return it->second;
}

void SrsBitrateSwitchManager::on_source_published(std::string stream, bool published)
{
    std::map<std::string, SrsBitrateTierState *>::iterator it = stream_index_.find(stream);
    if (it == stream_index_.end()) {
        return;
    }

    SrsBitrateTierState *state = it->second;
    state->published_ = published;

    if (!published) {
        state->keyframe_ms_ = 0;
        state->video_ms_ = 0;
        state->audio_ms_ = 0;
        state->audio_rollback_ = false;
        state->clear_audio();
    }
}

void SrsBitrateSwitchManager::on_source_video(std::string stream, int64_t timestamp_ms, bool keyframe, bool sequence_header)
{
    std::map<std::string, SrsBitrateTierState *>::iterator it = stream_index_.find(stream);
    if (it == stream_index_.end()) {
        return;
    }

    SrsBitrateTierState *state = it->second;
    state->video_ms_ = timestamp_ms;

    if (sequence_header) {
        state->has_video_sh_ = true;
    }

    if (keyframe) {
        state->keyframe_ms_ = timestamp_ms;
    }
}

void SrsBitrateSwitchManager::on_source_audio(std::string stream, int64_t timestamp_ms, SrsMediaPacket *msg)
{
    std::map<std::string, SrsBitrateTierState *>::iterator it = stream_index_.find(stream);
    if (it == stream_index_.end()) {
        return;
    }

    SrsBitrateTierState *state = it->second;

    if (state->audio_ms_ > 0 && timestamp_ms < state->audio_ms_) {
        state->audio_rollback_ = true;
    } else if (timestamp_ms >= state->audio_ms_) {
        state->audio_rollback_ = false;
    }
    state->audio_ms_ = timestamp_ms;
    state->has_audio_sh_ = true;

    if (!msg || audio_fill_ms_ <= 0) {
        return;
    }

    SrsMediaPacket *copy = msg->copy();
    state->audio_packets_.push_back(copy);

    while (!state->audio_packets_.empty()) {
        SrsMediaPacket *first = state->audio_packets_.front();
        if (timestamp_ms - first->timestamp_ <= audio_fill_ms_ && state->audio_packets_.size() < 256) {
            break;
        }

        srs_freep(first);
        state->audio_packets_.erase(state->audio_packets_.begin());
    }
}

SrsBitrateSwitchCode SrsBitrateSwitchManager::prepare_switch(std::string group, std::string tier, int64_t play_ms, int64_t now_ms, SrsBitrateSwitchPoint **point)
{
    if (point) {
        *point = NULL;
    }

    SrsBitrateSwitchStats *stats = ensure_stats(group);
    stats->attempts_++;

    SrsBitrateTierState *target = find_tier(group, tier);
    if (!target) {
        return reject(group, SrsBitrateSwitchUnknownTier, point);
    }

    if (!target->published_) {
        return reject(group, SrsBitrateSwitchNotReady, point);
    }

    if (target->audio_rollback_) {
        return reject(group, SrsBitrateSwitchAudioRollback, point);
    }

    if (target->keyframe_ms_ <= 0 || target->keyframe_ms_ < play_ms) {
        return reject(group, SrsBitrateSwitchNoKeyframe, point);
    }

    std::map<std::string, int64_t>::iterator lit = last_switch_ms_.find(group);
    if (min_interval_ms_ > 0 && lit != last_switch_ms_.end()) {
        int64_t last_switch = lit->second;
        if (now_ms - last_switch < min_interval_ms_) {
            return reject(group, SrsBitrateSwitchTooFrequent, point);
        }
    }

    int64_t switch_point_ms = target->keyframe_ms_;
    int64_t buffer_ms = prebuffer_ms_;
    if (switch_point_ms > play_ms) {
        buffer_ms += switch_point_ms - play_ms;
    }

    int64_t audio_fill_ms = 0;
    std::map<std::string, std::string>::iterator ait = active_tiers_.find(group);
    if (ait != active_tiers_.end()) {
        SrsBitrateTierState *active = find_tier(group, ait->second);
        if (active && active->audio_ms_ > 0 && switch_point_ms > active->audio_ms_) {
            audio_fill_ms = switch_point_ms - active->audio_ms_;
            if (audio_fill_ms_ > 0 && audio_fill_ms > audio_fill_ms_) {
                audio_fill_ms = audio_fill_ms_;
            }
        }
    }

    SrsBitrateSwitchPoint *plan = new SrsBitrateSwitchPoint();
    plan->stream_ = group;
    plan->tier_ = tier;
    plan->target_stream_ = target->stream_;
    plan->bitrate_ = target->bitrate_;
    plan->switch_point_ms_ = switch_point_ms;
    plan->buffer_ms_ = buffer_ms;
    plan->audio_fill_ms_ = audio_fill_ms;
    plan->play_ms_ = play_ms;
    plan->prepared_at_ms_ = now_ms;

    SrsBitrateSwitchKey key(group, tier, switch_point_ms);
    std::map<SrsBitrateSwitchKey, SrsBitrateSwitchPoint *>::iterator pit = switch_points_.find(key);
    if (pit != switch_points_.end()) {
        SrsBitrateSwitchPoint *old = pit->second;
        srs_freep(old);
    }
    switch_points_[key] = plan;

    pending_[srs_bitrate_switch_pending_key(group, tier)] = plan;
    stats->prepared_++;

    if (point) {
        *point = plan;
    }
    return SrsBitrateSwitchOK;
}

SrsBitrateSwitchCode SrsBitrateSwitchManager::execute_switch(std::string group, std::string tier, int64_t now_ms, SrsBitrateSwitchPoint **point)
{
    if (point) {
        *point = NULL;
    }

    SrsBitrateSwitchStats *stats = ensure_stats(group);

    std::map<std::string, SrsBitrateSwitchPoint *>::iterator pit = pending_.find(srs_bitrate_switch_pending_key(group, tier));
    if (pit == pending_.end()) {
        stats->attempts_++;
        return reject(group, SrsBitrateSwitchNoPlan, point);
    }

    SrsBitrateSwitchPoint *plan = pit->second;

    SrsBitrateTierState *target = find_tier(group, tier);
    if (!target) {
        pending_.erase(pit);
        return reject(group, SrsBitrateSwitchUnknownTier, point);
    }

    if (!target->published_) {
        pending_.erase(pit);
        return reject(group, SrsBitrateSwitchNotReady, point);
    }

    if (target->keyframe_ms_ <= 0 || target->keyframe_ms_ < plan->switch_point_ms_) {
        pending_.erase(pit);
        return reject(group, SrsBitrateSwitchNoKeyframe, point);
    }

    if (target->audio_rollback_) {
        pending_.erase(pit);
        return reject(group, SrsBitrateSwitchAudioRollback, point);
    }

    std::map<std::string, int64_t>::iterator lit = last_switch_ms_.find(group);
    if (min_interval_ms_ > 0 && lit != last_switch_ms_.end()) {
        int64_t last_switch = lit->second;
        if (now_ms - last_switch < min_interval_ms_) {
            pending_.erase(pit);
            return reject(group, SrsBitrateSwitchTooFrequent, point);
        }
    }

    stats->executed_++;
    stats->succeeded_++;
    stats->total_buffer_ms_ += plan->buffer_ms_;
    stats->max_buffer_ms_ = srs_max(stats->max_buffer_ms_, plan->buffer_ms_);
    stats->total_audio_fill_ms_ += plan->audio_fill_ms_;

    int64_t latency_ms = now_ms - plan->prepared_at_ms_;
    if (latency_ms < 0) {
        latency_ms = 0;
    }
    stats->total_latency_ms_ += latency_ms;
    stats->max_latency_ms_ = srs_max(stats->max_latency_ms_, latency_ms);

    last_switch_ms_[group] = now_ms;
    active_tiers_[group] = tier;
    pending_.erase(pit);

    if (point) {
        *point = plan;
    }
    return SrsBitrateSwitchOK;
}

SrsBitrateSwitchCode SrsBitrateSwitchManager::abort_switch(std::string group, std::string tier, SrsBitrateSwitchCode code)
{
    pending_.erase(srs_bitrate_switch_pending_key(group, tier));

    SrsBitrateSwitchPoint *point = NULL;
    return reject(group, code, &point);
}

SrsBitrateSwitchStats SrsBitrateSwitchManager::stats(std::string group)
{
    SrsBitrateSwitchStats *stats = ensure_stats(group);
    return *stats;
}

bool SrsBitrateSwitchManager::get_point(std::string group, std::string tier, int64_t switch_point_ms, SrsBitrateSwitchPoint **point)
{
    if (point) {
        *point = NULL;
    }

    SrsBitrateSwitchKey key(group, tier, switch_point_ms);
    std::map<SrsBitrateSwitchKey, SrsBitrateSwitchPoint *>::iterator it = switch_points_.find(key);
    if (it == switch_points_.end()) {
        return false;
    }

    if (point) {
        *point = it->second;
    }
    return true;
}

SrsBitrateSwitchPoint *SrsBitrateSwitchManager::pending(std::string group, std::string tier)
{
    std::map<std::string, SrsBitrateSwitchPoint *>::iterator it = pending_.find(srs_bitrate_switch_pending_key(group, tier));
    if (it == pending_.end()) {
        return NULL;
    }

    return it->second;
}

void SrsBitrateSwitchManager::table_dump(std::string group, std::vector<SrsBitrateSwitchPoint *> &points)
{
    points.clear();

    std::map<SrsBitrateSwitchKey, SrsBitrateSwitchPoint *>::iterator it;
    for (it = switch_points_.begin(); it != switch_points_.end(); ++it) {
        SrsBitrateSwitchPoint *point = it->second;
        if (point->stream_ == group) {
            points.push_back(point);
        }
    }

    std::sort(points.begin(), points.end(), srs_bitrate_switch_point_less);
}

std::string SrsBitrateSwitchManager::active_tier(std::string group)
{
    std::map<std::string, std::string>::iterator it = active_tiers_.find(group);
    if (it == active_tiers_.end()) {
        return "";
    }

    return it->second;
}

int64_t SrsBitrateSwitchManager::last_switch_at(std::string group)
{
    std::map<std::string, int64_t>::iterator it = last_switch_ms_.find(group);
    if (it == last_switch_ms_.end()) {
        return 0;
    }

    return it->second;
}

srs_error_t SrsBitrateSwitchManager::copy_audio_fill(std::string stream, int64_t from_ms, int64_t to_ms, std::vector<SrsMediaPacket *> &packets)
{
    srs_error_t err = srs_success;

    if (from_ms <= 0 || to_ms <= from_ms) {
        return err;
    }

    std::map<std::string, SrsBitrateTierState *>::iterator it = stream_index_.find(stream);
    if (it == stream_index_.end()) {
        return err;
    }

    SrsBitrateTierState *state = it->second;
    for (int i = 0; i < (int)state->audio_packets_.size(); i++) {
        SrsMediaPacket *msg = state->audio_packets_.at(i);
        if (msg->timestamp_ <= from_ms || msg->timestamp_ > to_ms) {
            continue;
        }

        packets.push_back(msg->copy());
    }

    return err;
}
