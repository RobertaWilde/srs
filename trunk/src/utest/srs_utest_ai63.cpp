//
// Copyright (c) 2013-2026 The SRS Authors
//
// SPDX-License-Identifier: MIT
//

#include <srs_utest_ai63.hpp>

#include <srs_app_bitrate_switch.hpp>
#include <srs_core_platform.hpp>
#include <srs_kernel_packet.hpp>
#include <srs_utest_manual_config.hpp>

using namespace std;

static void ai63_configure_two_tiers(SrsBitrateSwitchManager &m)
{
    m.configure("live/livestream", "high", "live/livestream_high", 3000);
    m.configure("live/livestream", "low", "live/livestream_low", 800);
    m.on_source_published("live/livestream_high", true);
    m.on_source_published("live/livestream_low", true);
}

static int64_t ai63_now_us()
{
    struct timeval tv;
    srs_gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

VOID TEST(Ai63BitrateSwitchTest, TableIsKeyedByStreamTierSwitchPointAndBuffer)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_high", 800, true, false);
    m.on_source_audio("live/livestream_high", 750, NULL);
    m.on_source_video("live/livestream_low", 1000, true, false);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 800, 1000, &point));
    ASSERT_TRUE(point != NULL);
    EXPECT_EQ(1000, point->switch_point_ms_);
    EXPECT_EQ(400, point->buffer_ms_);

    SrsBitrateSwitchPoint *found = NULL;
    ASSERT_TRUE(m.get_point("live/livestream", "low", 1000, &found));
    ASSERT_TRUE(found != NULL);
    EXPECT_EQ("live/livestream", found->stream_);
    EXPECT_EQ("low", found->tier_);
    EXPECT_EQ("live/livestream_low", found->target_stream_);
    EXPECT_EQ(400, found->buffer_ms_);
    EXPECT_EQ(1000, found->switch_point_ms_);
}

VOID TEST(Ai63BitrateSwitchTest, SwitchPointAlignsToTargetKeyframe)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_low", 900, true, false);
    m.on_source_video("live/livestream_low", 1000, true, false);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 950, 1000, &point));
    ASSERT_TRUE(point != NULL);
    EXPECT_EQ(1000, point->switch_point_ms_);
    EXPECT_EQ(250, point->buffer_ms_);

    ASSERT_EQ(SrsBitrateSwitchNoKeyframe, m.prepare_switch("live/livestream", "low", 1050, 1100, &point));
    EXPECT_TRUE(point == NULL);
}

VOID TEST(Ai63BitrateSwitchTest, AudioFillCoversTheGapToTheSwitchPoint)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_high", 800, true, false);
    m.on_source_audio("live/livestream_high", 900, NULL);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "high", 700, 800, &point));
    ASSERT_EQ(SrsBitrateSwitchOK, m.execute_switch("live/livestream", "high", 800, &point));

    m.on_source_video("live/livestream_low", 1200, true, false);
    m.on_source_audio("live/livestream_low", 1150, NULL);

    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 1000, 1300, &point));
    ASSERT_TRUE(point != NULL);
    EXPECT_EQ(1200, point->switch_point_ms_);
    EXPECT_EQ(400, point->buffer_ms_);
    EXPECT_EQ(300, point->audio_fill_ms_);
}

VOID TEST(Ai63BitrateSwitchTest, TargetWithoutKeyframeIsRejected)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchNoKeyframe, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_TRUE(point == NULL);
    EXPECT_EQ(1, m.stats("live/livestream").no_keyframe_);
}

VOID TEST(Ai63BitrateSwitchTest, TargetNotPublishedIsRejected)
{
    SrsBitrateSwitchManager m;
    m.configure("live/livestream", "low", "live/livestream_low", 800);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchNotReady, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_TRUE(point == NULL);
    EXPECT_EQ(1, m.stats("live/livestream").not_ready_);
}

VOID TEST(Ai63BitrateSwitchTest, TooFrequentSwitchIsRejected)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_high", 800, true, false);
    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "high", 700, 800, &point));
    ASSERT_EQ(SrsBitrateSwitchOK, m.execute_switch("live/livestream", "high", 800, &point));

    m.on_source_video("live/livestream_low", 1000, true, false);
    ASSERT_EQ(SrsBitrateSwitchTooFrequent, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_TRUE(point == NULL);
    EXPECT_EQ(1, m.stats("live/livestream").too_frequent_);
}

VOID TEST(Ai63BitrateSwitchTest, AudioTimestampRollbackIsRejectedUntilRecovered)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_low", 1000, true, false);
    m.on_source_audio("live/livestream_low", 1000, NULL);
    m.on_source_audio("live/livestream_low", 980, NULL);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchAudioRollback, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_TRUE(point == NULL);
    EXPECT_EQ(1, m.stats("live/livestream").audio_rollback_);

    m.on_source_audio("live/livestream_low", 1020, NULL);
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_TRUE(point != NULL);
}

VOID TEST(Ai63BitrateSwitchTest, ExecuteRequiresAPreparedPlan)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_low", 1000, true, false);
    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchNoPlan, m.execute_switch("live/livestream", "low", 1000, &point));
    ASSERT_TRUE(point == NULL);
    EXPECT_EQ(1, m.stats("live/livestream").no_plan_);
}

VOID TEST(Ai63BitrateSwitchTest, ExecuteUsesThePreparedBufferAndRecordsQuality)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);

    m.on_source_video("live/livestream_high", 800, true, false);
    m.on_source_video("live/livestream_low", 1200, true, false);
    m.on_source_audio("live/livestream_low", 1150, NULL);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 1000, 1200, &point));
    ASSERT_TRUE(point != NULL);
    EXPECT_EQ(400, point->buffer_ms_);

    ASSERT_EQ(SrsBitrateSwitchOK, m.execute_switch("live/livestream", "low", 1400, &point));
    ASSERT_TRUE(point != NULL);
    SrsBitrateSwitchStats s = m.stats("live/livestream");
    EXPECT_EQ(1, s.attempts_);
    EXPECT_EQ(1, s.prepared_);
    EXPECT_EQ(1, s.executed_);
    EXPECT_EQ(1, s.succeeded_);
    EXPECT_EQ(0, s.failed_);
    EXPECT_EQ(400, s.total_buffer_ms_);
    EXPECT_EQ(400, s.max_buffer_ms_);
    EXPECT_EQ(200, s.total_latency_ms_);
    EXPECT_EQ("low", m.active_tier("live/livestream"));
    EXPECT_EQ(1400, m.last_switch_at("live/livestream"));
}

VOID TEST(Ai63BitrateSwitchTest, QualityStatsCountEveryRejection)
{
    SrsBitrateSwitchManager m;
    m.set_limits(200, 0, 500);
    ai63_configure_two_tiers(m);
    m.on_source_published("live/livestream_low", false);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchNotReady, m.prepare_switch("live/livestream", "low", 900, 1000, &point));

    m.on_source_published("live/livestream_low", true);
    ASSERT_EQ(SrsBitrateSwitchNoKeyframe, m.prepare_switch("live/livestream", "low", 900, 1000, &point));

    m.on_source_video("live/livestream_high", 800, true, false);
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "high", 700, 800, &point));
    ASSERT_EQ(SrsBitrateSwitchOK, m.execute_switch("live/livestream", "high", 800, &point));

    m.on_source_video("live/livestream_low", 1000, true, false);
    m.on_source_audio("live/livestream_low", 1000, NULL);
    m.on_source_audio("live/livestream_low", 980, NULL);
    ASSERT_EQ(SrsBitrateSwitchAudioRollback, m.prepare_switch("live/livestream", "low", 900, 1000, &point));

    ASSERT_EQ(SrsBitrateSwitchNoPlan, m.execute_switch("live/livestream", "low", 1000, &point));

    SrsBitrateSwitchStats s = m.stats("live/livestream");
    EXPECT_EQ(5, s.attempts_);
    EXPECT_EQ(1, s.succeeded_);
    EXPECT_EQ(4, s.failed_);
    EXPECT_EQ(1, s.not_ready_);
    EXPECT_EQ(1, s.no_keyframe_);
    EXPECT_EQ(1, s.audio_rollback_);
    EXPECT_EQ(1, s.no_plan_);
    EXPECT_EQ(20, s.success_rate_percent());
    EXPECT_EQ(300, s.average_buffer_ms());
    EXPECT_EQ(0, s.average_latency_ms());
}

VOID TEST(Ai63BitrateSwitchTest, TenSwitchesPerSecondScheduleUnderOneMillisecond)
{
    SrsBitrateSwitchManager m;
    m.set_limits(200, 0, 500);
    m.configure("live/livestream", "t0", "live/livestream_t0", 3000);
    m.configure("live/livestream", "t1", "live/livestream_t1", 1500);
    m.configure("live/livestream", "t2", "live/livestream_t2", 800);
    m.configure("live/livestream", "t3", "live/livestream_t3", 400);
    m.on_source_published("live/livestream_t0", true);
    m.on_source_published("live/livestream_t1", true);
    m.on_source_published("live/livestream_t2", true);
    m.on_source_published("live/livestream_t3", true);

    static const char *tiers[] = {"t0", "t1", "t2", "t3"};
    static const char *streams[] = {"live/livestream_t0", "live/livestream_t1", "live/livestream_t2", "live/livestream_t3"};

    int64_t start = ai63_now_us();
    for (int i = 0; i < 10; i++) {
        int index = i % 4;
        m.on_source_video(streams[index], 1000 + i * 100, true, false);

        SrsBitrateSwitchPoint *point = NULL;
        ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", tiers[index], 1000 + i * 100, 1000 + i * 100, &point));
        ASSERT_EQ(SrsBitrateSwitchOK, m.execute_switch("live/livestream", tiers[index], 1000 + i * 100, &point));
    }
    int64_t elapsed = ai63_now_us() - start;

    EXPECT_LT(elapsed, 1000);
    EXPECT_EQ(10, m.stats("live/livestream").succeeded_);
}

VOID TEST(Ai63BitrateSwitchTest, TableDumpListsEveryPreparedPoint)
{
    SrsBitrateSwitchManager m;
    ai63_configure_two_tiers(m);
    m.set_limits(100, 0, 500);

    m.on_source_video("live/livestream_low", 1000, true, false);
    m.on_source_video("live/livestream_high", 1200, true, false);

    SrsBitrateSwitchPoint *point = NULL;
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "low", 900, 1000, &point));
    ASSERT_EQ(SrsBitrateSwitchOK, m.prepare_switch("live/livestream", "high", 1100, 1200, &point));

    vector<SrsBitrateSwitchPoint *> points;
    m.table_dump("live/livestream", points);
    ASSERT_EQ(2, (int)points.size());
    EXPECT_EQ(1000, points.at(0)->switch_point_ms_);
    EXPECT_EQ(1200, points.at(1)->switch_point_ms_);
}

VOID TEST(Ai63BitrateSwitchTest, AudioFillCopiesTheTargetAudioBeforeTheSwitch)
{
    srs_error_t err;

    SrsBitrateSwitchManager m;
    m.configure("live/livestream", "low", "live/livestream_low", 800);
    m.on_source_published("live/livestream_low", true);

    SrsMediaPacket msg;
    msg.message_type_ = SrsFrameTypeAudio;
    msg.timestamp_ = 900;
    m.on_source_audio("live/livestream_low", 900, &msg);
    msg.timestamp_ = 950;
    m.on_source_audio("live/livestream_low", 950, &msg);
    msg.timestamp_ = 1000;
    m.on_source_audio("live/livestream_low", 1000, &msg);
    msg.timestamp_ = 1050;
    m.on_source_audio("live/livestream_low", 1050, &msg);

    vector<SrsMediaPacket *> packets;
    HELPER_ASSERT_SUCCESS(m.copy_audio_fill("live/livestream_low", 900, 1000, packets));
    ASSERT_EQ(2, (int)packets.size());
    EXPECT_EQ(950, packets.at(0)->timestamp_);
    EXPECT_EQ(1000, packets.at(1)->timestamp_);
    srs_freep(packets.at(0));
    srs_freep(packets.at(1));
}

VOID TEST(Ai63BitrateSwitchTest, ConfigBuildsTheTierTable)
{
    srs_error_t err;

    MockSrsConfig config;
    string conf = _MIN_OK_CONF
                  "vhost __defaultVhost__ {"
                  " bitrate_switch {"
                  "  enabled on; app live; stream livestream; min_interval 500; prebuffer 200; audio_fill 500;"
                  "  tier 1080p { stream livestream_1080p; bitrate 3000; }"
                  "  tier 720p { stream livestream_720p; bitrate 1500; }"
                  " }"
                  "}";
    HELPER_ASSERT_SUCCESS(config.mock_parse(conf));
    HELPER_ASSERT_SUCCESS(config.check_config());

    SrsBitrateSwitchManager m;
    HELPER_ASSERT_SUCCESS(m.configure(&config));

    string group, tier;
    ASSERT_TRUE(m.find_group("/live/livestream_720p", group, tier));
    EXPECT_EQ("/live/livestream", group);
    EXPECT_EQ("720p", tier);
    ASSERT_TRUE(m.find_tier(group, "720p") != NULL);
    EXPECT_EQ(1500, m.find_tier(group, "720p")->bitrate_);
}
