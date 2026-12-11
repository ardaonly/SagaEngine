// SPDX-License-Identifier: MPL-2.0
#include <gtest/gtest.h>
#include <miniaudio.h>

#include <algorithm>
#include <array>

TEST(MiniaudioEngineTests, OfflineEngineRendersAnInMemoryClip)
{
    auto config = ma_engine_config_init();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = 48000;

    ma_engine engine{};
    ASSERT_EQ(ma_engine_init(&config, &engine), MA_SUCCESS);
    std::array<float, 512> input;
    input.fill(0.25f);
    ma_audio_buffer_ref buffer{};
    const auto initBuffer = ma_audio_buffer_ref_init(ma_format_f32, 2,
        input.data(), input.size() / 2, &buffer);
    EXPECT_EQ(initBuffer, MA_SUCCESS);
    if (initBuffer == MA_SUCCESS)
    {
        ma_sound sound{};
        const auto initSound = ma_sound_init_from_data_source(&engine, &buffer,
            MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &sound);
        EXPECT_EQ(initSound, MA_SUCCESS);
        if (initSound == MA_SUCCESS)
        {
            EXPECT_EQ(ma_sound_start(&sound), MA_SUCCESS);
            std::array<float, 512> output{};
            ma_uint64 framesRead = 0;
            EXPECT_EQ(ma_engine_read_pcm_frames(&engine, output.data(),
                output.size() / 2, &framesRead), MA_SUCCESS);
            EXPECT_EQ(framesRead, output.size() / 2);
            EXPECT_GT(*std::max_element(output.begin(), output.end()), 0.f);
            ma_sound_uninit(&sound);
        }
        ma_audio_buffer_ref_uninit(&buffer);
    }
    ma_engine_uninit(&engine);
}
