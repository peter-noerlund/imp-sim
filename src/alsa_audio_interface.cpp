#include "alsa_audio_interface.h"

#include <alsa/asoundlib.h>

#include <cstdint>
#include <format>
#include <span>
#include <vector>

namespace imp_sim
{

AlsaAudioInterface::AlsaAudioInterface()
{
    snd_pcm_t* handle = nullptr;
    int err = snd_pcm_open(&handle, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0)
    {
        throw std::runtime_error(std::format("Error opening audio device: {}", snd_strerror(err)));
    }

    m_handle.reset(handle);

    err = snd_pcm_set_params(m_handle.get(), SND_PCM_FORMAT_U8, SND_PCM_ACCESS_RW_INTERLEAVED, 1, 48000, 1, 50000);
    if (err < 0)
    {
        throw std::runtime_error(std::format("Error setting audio parameters: {}", snd_strerror(err)));
    }
}

AlsaAudioInterface::~AlsaAudioInterface()
{
    if (m_started)
    {
        std::unique_lock lock(m_mutex);
        m_stop = true;
        m_condition.notify_all();
        lock.unlock();

        m_thread.join();
    }
}

void AlsaAudioInterface::playFrequency(float frequency)
{
    if (!m_started)
    {
        m_thread = std::thread([this]()
                {
                    playThread();
                });
        m_started = true;
    }

    std::lock_guard lock(m_mutex);
    m_frequencies.push(frequency);
    m_condition.notify_all();
}

void AlsaAudioInterface::playThread()
{
    std::vector<std::uint8_t> audioBuffer(171);

    float frequency = 0.0;
    unsigned int period = 0;
    unsigned int sampleNo = 0;
    bool state = false;
    
    std::unique_lock lock(m_mutex);
    while (!m_stop)
    {
        if (m_frequencies.empty())
        {
            lock.unlock();
            snd_pcm_pause(m_handle.get(), 1);
            lock.lock();
            while (!m_stop && m_frequencies.empty())
            {
                m_condition.wait(lock);
            }
            if (m_stop)
            {
                break;
            }
            lock.unlock();
            snd_pcm_pause(m_handle.get(), 0);
            lock.lock();
        }

        auto nextFrequency = m_frequencies.front();
        m_frequencies.pop();
        lock.unlock();

        if (nextFrequency != frequency)
        {
            frequency = nextFrequency;
            sampleNo = 0;
            period = frequency == 0 ? 0 : 24000 / frequency;
        }

        for (auto& sample : audioBuffer)
        {
            sample = state ? 127 + 32 : 127 - 32;
            if (period != 0 && ++sampleNo >= period)
            {
                state = !state;
                sampleNo = 0;
            }
        }

        std::span<const std::uint8_t> samples(audioBuffer);
        while (!samples.empty())
        {
            auto cnt = snd_pcm_writei(m_handle.get(), samples.data(), samples.size());
            if (cnt < 0)
            {
                throw std::runtime_error(std::format("Error writing audio samples: {}", snd_strerror(cnt)));
            }
            samples = samples.subspan(cnt);
        }

        lock.lock();
    }
}

} // namespace imp_sim
