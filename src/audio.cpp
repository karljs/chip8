#include "audio.h"

#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <print>

Audio::Audio(float tone_hz, float volume)
    : tone_hz_{tone_hz}, volume_{volume} {
  const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, SAMPLE_RATE};
  stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                      audio_callback, this);
  if (!stream_) {
    std::println(stderr, "Failed to open audio device: {}", SDL_GetError());
    return;
  }
  SDL_ResumeAudioStreamDevice(stream_);
}

Audio::~Audio() {
  if (stream_) {
    SDL_DestroyAudioStream(stream_);
  }
}

void SDLCALL Audio::audio_callback(void *userdata, SDL_AudioStream *stream,
                                   int additional_amount, int /*total*/) {
  static_cast<Audio *>(userdata)->fill(stream, additional_amount);
}

void Audio::fill(SDL_AudioStream *stream, int additional_amount) {
  const bool playing = playing_.load(std::memory_order_relaxed);
  if (!playing) {
    phase_ = 0.0;
  }

  const double phase_inc = tone_hz_ / SAMPLE_RATE;

  std::array<float, 512> buf{};
  int remaining = additional_amount / static_cast<int>(sizeof(float));
  while (remaining > 0) {
    const int chunk =
        std::min(remaining, static_cast<int>(buf.size()));
    for (int i = 0; i < chunk; ++i) {
      if (playing) {
        buf[i] = (phase_ < 0.5) ? volume_ : -volume_;
        phase_ += phase_inc;
        if (phase_ >= 1.0) {
          phase_ -= 1.0;
        }
      } else {
        buf[i] = 0.0f;
      }
    }
    SDL_PutAudioStreamData(stream, buf.data(),
                           chunk * static_cast<int>(sizeof(float)));
    remaining -= chunk;
  }
}
