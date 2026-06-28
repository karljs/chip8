#pragma once

#include <SDL3/SDL_audio.h>
#include <atomic>

// square-wave buzzer on a background audio thread, silent until set_playing(true)
class Audio {
public:
  Audio(float tone_hz, float volume);
  ~Audio();

  Audio(const Audio &) = delete;
  Audio &operator=(const Audio &) = delete;

  bool ok() const { return stream_ != nullptr; }

  void set_playing(bool playing) {
    playing_.store(playing, std::memory_order_relaxed);
  }

private:
  static void SDLCALL audio_callback(void *userdata, SDL_AudioStream *stream,
                                     int additional_amount, int total_amount);
  void fill(SDL_AudioStream *stream, int additional_amount);

  static constexpr int SAMPLE_RATE = 44100;

  SDL_AudioStream *stream_{nullptr};
  std::atomic<bool> playing_{false};
  const float tone_hz_;
  const float volume_;
  double phase_{0.0}; // audio thread only
};
