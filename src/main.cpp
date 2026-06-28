#include "audio.h"
#include "chip8.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_video.h>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>

namespace {

constexpr int VIDEO_WIDTH = Chip8::DISPLAY_WIDTH;
constexpr int VIDEO_HEIGHT = Chip8::DISPLAY_HEIGHT;

struct Options {
  std::string rom_path;
  int scale = 10;
  int cycles_per_frame = 8;
  std::uint32_t on_color = 0xFFFFFF;
  std::uint32_t off_color = 0x000000;
  float fade = 0.85f;
  int persist = 2;
  float tone_hz = 440.0f;
  float volume = 0.1f;
  bool mute = false;
  Quirks quirks;
};

void print_usage(std::FILE *out) {
  std::println(out, R"(Usage: chip8 [options] <ROM file>

Display:
  --scale N         window scale factor (default 10)
  --speed N         instructions per 60Hz frame (default 8). the global clock:
                    higher cuts the hitch on heavy draws but also speeds up
                    anything not paced by the delay timer
  --on-color HEX    foreground RRGGBB (default FFFFFF)
  --off-color HEX   background RRGGBB (default 000000)
  --persist N       frames to keep a pixel lit before it fades (default 2).
                    hides the gaps when a sprite is erased then redrawn
  --fade F          fade per frame after that, 0.0 to <1.0 (default 0.85).
                    longer = longer motion trails

Audio:
  --tone HZ         buzzer frequency (default 440)
  --volume V        buzzer volume 0.0 to 1.0 (default 0.1)
  --mute            no audio

Quirks (default is modern CHIP-48/SUPER-CHIP):
  --shift-vy        8XY6/8XYE shift Vy into Vx
  --load-store-inc  FX55/FX65 increment I by x+1
  --jump-vx         BNNN uses VX (BXNN) instead of V0
  --vf-reset        AND/OR/XOR reset VF to 0
  --clip            sprites clip at edges instead of wrapping

  -h, --help        this help)");
}

// parse helpers, return false on junk input
bool parse_int(std::string_view s, int &out) {
  auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc{} && ptr == s.data() + s.size();
}

bool parse_hex(std::string_view s, std::uint32_t &out) {
  if (s.starts_with('#')) {
    s.remove_prefix(1);
  }
  auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out, 16);
  return ec == std::errc{} && ptr == s.data() + s.size();
}

bool parse_float(std::string_view s, float &out) {
  auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc{} && ptr == s.data() + s.size();
}

// error carries a message; is_help means "print usage and exit cleanly", not a
// failure, so it rides along in the unexpected channel
struct ParseError {
  std::string message{};
  bool is_help = false;
};

std::expected<Options, ParseError> parse_args(int argc, char **argv) {
  Options opts;
  bool have_rom = false;

  // grab the value after a flag, or nullptr if it's missing
  auto next_value = [&](int &i) -> const char * {
    return (i + 1 < argc) ? argv[++i] : nullptr;
  };
  auto bad = [](std::string m) {
    return std::unexpected(ParseError{std::move(m)});
  };

  for (int i = 1; i < argc; ++i) {
    std::string_view arg{argv[i]};

    if (arg == "-h" || arg == "--help") {
      return std::unexpected(ParseError{.is_help = true});
    } else if (arg == "--mute") {
      opts.mute = true;
    } else if (arg == "--shift-vy") {
      opts.quirks.shift_vy = true;
    } else if (arg == "--load-store-inc") {
      opts.quirks.load_store_inc_i = true;
    } else if (arg == "--jump-vx") {
      opts.quirks.jump_vx = true;
    } else if (arg == "--vf-reset") {
      opts.quirks.vf_reset = true;
    } else if (arg == "--clip") {
      opts.quirks.clip_sprites = true;
    } else if (arg == "--scale") {
      const char *v = next_value(i);
      if (!v || !parse_int(v, opts.scale) || opts.scale < 1) {
        return bad("Invalid --scale value");
      }
    } else if (arg == "--speed") {
      const char *v = next_value(i);
      if (!v || !parse_int(v, opts.cycles_per_frame) ||
          opts.cycles_per_frame < 1) {
        return bad("Invalid --speed value");
      }
    } else if (arg == "--on-color") {
      const char *v = next_value(i);
      if (!v || !parse_hex(v, opts.on_color)) {
        return bad("Invalid --on-color value (expected RRGGBB hex)");
      }
    } else if (arg == "--off-color") {
      const char *v = next_value(i);
      if (!v || !parse_hex(v, opts.off_color)) {
        return bad("Invalid --off-color value (expected RRGGBB hex)");
      }
    } else if (arg == "--persist") {
      const char *v = next_value(i);
      if (!v || !parse_int(v, opts.persist) || opts.persist < 0) {
        return bad("Invalid --persist value (expected >= 0)");
      }
    } else if (arg == "--fade") {
      const char *v = next_value(i);
      if (!v || !parse_float(v, opts.fade) || opts.fade < 0.0f ||
          opts.fade >= 1.0f) {
        return bad("Invalid --fade value (expected 0.0 to <1.0)");
      }
    } else if (arg == "--tone") {
      const char *v = next_value(i);
      if (!v || !parse_float(v, opts.tone_hz) || opts.tone_hz <= 0.0f) {
        return bad("Invalid --tone value");
      }
    } else if (arg == "--volume") {
      const char *v = next_value(i);
      if (!v || !parse_float(v, opts.volume) || opts.volume < 0.0f ||
          opts.volume > 1.0f) {
        return bad("Invalid --volume value (expected 0.0 to 1.0)");
      }
    } else if (arg.starts_with('-') && arg != "-") {
      return bad(std::format("Unknown option: {}", arg));
    } else if (!have_rom) {
      opts.rom_path = arg;
      have_rom = true;
    } else {
      return bad(std::format("Unexpected argument: {}", arg));
    }
  }

  if (!have_rom) {
    return bad("No ROM file specified");
  }
  return opts;
}

struct Color {
  std::uint8_t r, g, b;

  static Color from_rgb24(std::uint32_t hex) {
    return {static_cast<std::uint8_t>((hex >> 16) & 0xFF),
            static_cast<std::uint8_t>((hex >> 8) & 0xFF),
            static_cast<std::uint8_t>(hex & 0xFF)};
  }

  std::uint32_t rgba8888() const {
    return (std::uint32_t{r} << 24) | (std::uint32_t{g} << 16) |
           (std::uint32_t{b} << 8) | 0xFF;
  }
};

// lerp between two colors, t in [0,1]
Color lerp(Color off, Color on, float t) {
  auto chan = [t](std::uint8_t a, std::uint8_t b) {
    return static_cast<std::uint8_t>(a + (b - a) * t);
  };
  return {chan(off.r, on.r), chan(off.g, on.g), chan(off.b, on.b)};
}

// runs SDL_Quit last, after the SDL objects are destroyed
struct SDLContext {
  ~SDLContext() { SDL_Quit(); }
};

} // namespace

int main(int argc, char **argv) {
  auto parsed = parse_args(argc, argv);
  if (!parsed) {
    if (parsed.error().is_help) {
      print_usage(stdout);
      return 0;
    }
    std::println(stderr, "{}", parsed.error().message);
    print_usage(stderr);
    return 1;
  }
  const Options opts = *parsed;

  Chip8 chip8{opts.quirks};
  try {
    chip8.load(load_rom(opts.rom_path));
  } catch (const std::exception &e) {
    std::println(stderr, "{}", e.what());
    return 1;
  }

  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::println(stderr, "Failed to initialize SDL: {}", SDL_GetError());
    return 1;
  }
  SDLContext sdl_context;

  auto window = std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>(
      SDL_CreateWindow("CHIP-8 Emulator", VIDEO_WIDTH * opts.scale,
                       VIDEO_HEIGHT * opts.scale, 0),
      SDL_DestroyWindow);
  if (!window) {
    std::println(stderr, "Failed to create window: {}", SDL_GetError());
    return 1;
  }

  auto renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>(
      SDL_CreateRenderer(window.get(), nullptr), SDL_DestroyRenderer);

  auto texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>(
      SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_RGBA8888,
                        SDL_TEXTUREACCESS_STREAMING, VIDEO_WIDTH, VIDEO_HEIGHT),
      SDL_DestroyTexture);
  SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST);

  std::optional<Audio> audio;
  if (!opts.mute) {
    audio.emplace(opts.tone_hz, opts.volume);
    if (!audio->ok()) {
      audio.reset(); // no device, run silent
    }
  }

  const Color on = Color::from_rgb24(opts.on_color);
  const Color off = Color::from_rgb24(opts.off_color);

  bool quit = false;
  SDL_Event event;
  std::array<uint8_t, VIDEO_WIDTH * VIDEO_HEIGHT> decay{};
  std::array<uint8_t, VIDEO_WIDTH * VIDEO_HEIGHT> hold{};

  constexpr auto FRAME_PERIOD = std::chrono::microseconds(16667); // 60 Hz
  auto next_frame = std::chrono::steady_clock::now();

  constexpr std::array<SDL_Scancode, 16> keymap = {
      SDL_SCANCODE_X, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3,
      SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_A,
      SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_C,
      SDL_SCANCODE_4, SDL_SCANCODE_R, SDL_SCANCODE_F, SDL_SCANCODE_V};

  while (!quit) {
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT) {
        quit = true;
      }
      if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        bool pressed = (event.type == SDL_EVENT_KEY_DOWN);
        SDL_Scancode scancode = event.key.scancode;
        auto it = std::ranges::find(keymap, scancode);
        if (it != keymap.end()) {
          chip8.set_key(static_cast<std::uint8_t>(it - keymap.begin()), pressed);
        }
      }
    }

    for (int i = 0; i < opts.cycles_per_frame; ++i) {
      chip8.emulate_cycle();
    }
    chip8.tick_timers();

    if (audio) {
      audio->set_playing(chip8.sound_active());
    }

    // games erase + redraw sprites with XOR, so a sprite is briefly gone
    // between the two. hold each pixel lit for a few frames (--persist) to hide
    // that gap, then fade it out (--fade) so real erases still leave a trail.
    chip8.clear_draw_flag();
    std::array<uint32_t, VIDEO_WIDTH * VIDEO_HEIGHT> pixels{};
    for (auto [gv, d, h, px] : std::views::zip(chip8.gfx(), decay, hold, pixels)) {
      if (std::to_integer<uint8_t>(gv)) {
        d = 255;
        h = static_cast<uint8_t>(opts.persist);
      } else if (h > 0) {
        --h; // still holding, stay lit
      } else {
        d = static_cast<uint8_t>(d * opts.fade);
      }
      px = lerp(off, on, d / 255.0f).rgba8888();
    }
    SDL_UpdateTexture(texture.get(), nullptr, pixels.data(),
                      VIDEO_WIDTH * sizeof(uint32_t));
    SDL_RenderClear(renderer.get());
    SDL_RenderTexture(renderer.get(), texture.get(), nullptr, nullptr);
    SDL_RenderPresent(renderer.get());

    // sleep to the next 60Hz tick so timers stay accurate (not a fixed delay)
    next_frame += FRAME_PERIOD;
    auto now = std::chrono::steady_clock::now();
    if (now < next_frame) {
      std::this_thread::sleep_until(next_frame);
    } else {
      next_frame = now; // behind, give up catching up
    }
  }
}
