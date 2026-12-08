//
// Copyright (c) 2013-2026 The SRS Authors
//
// SPDX-License-Identifier: MIT
//

#ifndef SRS_APP_BITRATE_SWITCH_HPP
#define SRS_APP_BITRATE_SWITCH_HPP

#include <srs_core.hpp>

#include <map>
#include <string>
#include <vector>

class SrsConfig;
class SrsConfDirective;
class SrsMediaPacket;
class SrsRtmpSource;

enum SrsBitrateSwitchCode {
    SrsBitrateSwitchOK = 0,
    SrsBitrateSwitchNoKeyframe,
    SrsBitrateSwitchNotReady,
    SrsBitrateSwitchTooFrequent,
    SrsBitrateSwitchAudioRollback,
    SrsBitrateSwitchUnknownTier,
    SrsBitrateSwitchNoPlan,
};

extern const char *srs_bitrate_switch_code_str(SrsBitrateSwitchCode code);

class SrsBitrateSwitchStats
{
public:
    int64_t attempts_;
    int64_t prepared_;
    int64_t executed_;
    int64_t succeeded_;
    int64_t failed_;
    int64_t no_keyframe_;
    int64_t not_ready_;
    int64_t too_frequent_;
    int64_t audio_rollback_;
    int64_t unknown_tier_;
    int64_t no_plan_;

public:
    int64_t total_buffer_ms_;
    int64_t max_buffer_ms_;
    int64_t total_audio_fill_ms_;
    int64_t total_latency_ms_;
    int64_t max_latency_ms_;

public:
    SrsBitrateSwitchStats();
    virtual ~SrsBitrateSwitchStats();

public:
    virtual int64_t success_rate_percent();
    virtual int64_t average_buffer_ms();
    virtual int64_t average_audio_fill_ms();
    virtual int64_t average_latency_ms();
};

class SrsBitrateSwitchPoint
{
public:
    std::string stream_;
    std::string tier_;
    std::string target_stream_;
    int bitrate_;

public:
    int64_t switch_point_ms_;
    int64_t buffer_ms_;
    int64_t audio_fill_ms_;
    int64_t play_ms_;
    int64_t prepared_at_ms_;

public:
    SrsBitrateSwitchPoint();
    virtual ~SrsBitrateSwitchPoint();
};

class SrsBitrateTierState
{
public:
    std::string stream_;
    std::string group_;
    std::string tier_;
    int bitrate_;

public:
    bool published_;
    bool has_video_sh_;
    bool has_audio_sh_;
    bool audio_rollback_;

public:
    int64_t video_ms_;
    int64_t audio_ms_;
    int64_t keyframe_ms_;

public:
    std::vector<SrsMediaPacket *> audio_packets_;

public:
    SrsBitrateTierState();
    virtual ~SrsBitrateTierState();

public:
    virtual void clear_audio();
};

class SrsBitrateSwitchKey
{
public:
    std::string stream_;
    std::string tier_;
    int64_t switch_point_ms_;

public:
    SrsBitrateSwitchKey();
    SrsBitrateSwitchKey(std::string stream, std::string tier, int64_t switch_point_ms);
    virtual ~SrsBitrateSwitchKey();

public:
    virtual bool operator<(const SrsBitrateSwitchKey &r) const;
};

class SrsBitrateSwitchManager
{
// clang-format off
SRS_DECLARE_PRIVATE: // clang-format on
    int64_t prebuffer_ms_;
    int64_t min_interval_ms_;
    int64_t audio_fill_ms_;

// clang-format off
SRS_DECLARE_PRIVATE: // clang-format on
    std::map<std::string, std::map<std::string, SrsBitrateTierState *> > tiers_;
    std::map<std::string, SrsBitrateTierState *> stream_index_;
    std::map<SrsBitrateSwitchKey, SrsBitrateSwitchPoint *> switch_points_;
    std::map<std::string, SrsBitrateSwitchPoint *> pending_;
    std::map<std::string, SrsBitrateSwitchStats *> stats_;
    std::map<std::string, std::string> active_tiers_;
    std::map<std::string, int64_t> last_switch_ms_;
    std::map<std::string, SrsRtmpSource *> sources_;

// clang-format off
SRS_DECLARE_PRIVATE: // clang-format on
    virtual SrsBitrateSwitchStats *ensure_stats(std::string group);
    virtual SrsBitrateSwitchCode reject(std::string group, SrsBitrateSwitchCode code, SrsBitrateSwitchPoint **point);

public:
    SrsBitrateSwitchManager();
    virtual ~SrsBitrateSwitchManager();

public:
    virtual void configure(std::string group, std::string tier, std::string stream, int bitrate);
    virtual srs_error_t configure(SrsConfig *config);
    virtual void set_limits(int64_t prebuffer_ms, int64_t min_interval_ms, int64_t audio_fill_ms);

public:
    virtual bool find_group(std::string stream, std::string &group, std::string &tier);
    virtual bool has_group(std::string group);
    virtual SrsBitrateTierState *find_tier(std::string group, std::string tier);
    virtual void bind_source(std::string stream, SrsRtmpSource *source);
    virtual SrsRtmpSource *find_source(std::string stream);

public:
    virtual void on_source_published(std::string stream, bool published);
    virtual void on_source_video(std::string stream, int64_t timestamp_ms, bool keyframe, bool sequence_header);
    virtual void on_source_audio(std::string stream, int64_t timestamp_ms, SrsMediaPacket *msg);

public:
    virtual SrsBitrateSwitchCode prepare_switch(std::string group, std::string tier, int64_t play_ms, int64_t now_ms, SrsBitrateSwitchPoint **point);
    virtual SrsBitrateSwitchCode execute_switch(std::string group, std::string tier, int64_t now_ms, SrsBitrateSwitchPoint **point);
    virtual SrsBitrateSwitchCode abort_switch(std::string group, std::string tier, SrsBitrateSwitchCode code);

public:
    virtual SrsBitrateSwitchStats stats(std::string group);
    virtual bool get_point(std::string group, std::string tier, int64_t switch_point_ms, SrsBitrateSwitchPoint **point);
    virtual SrsBitrateSwitchPoint *pending(std::string group, std::string tier);
    virtual void table_dump(std::string group, std::vector<SrsBitrateSwitchPoint *> &points);
    virtual std::string active_tier(std::string group);
    virtual int64_t last_switch_at(std::string group);

public:
    virtual srs_error_t copy_audio_fill(std::string stream, int64_t from_ms, int64_t to_ms, std::vector<SrsMediaPacket *> &packets);
};

extern SrsBitrateSwitchManager *_srs_bitrate_switches;

#endif
