#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <random>
#include <span>
#include <vector>

// read a rom off disk, throws if it can't be opened
std::vector<std::byte> load_rom(const std::filesystem::path &path);

// behavior that differs between chip-8 variants. defaults are modern
// (CHIP-48/SUPER-CHIP); flip these for original COSMAC VIP.
struct Quirks {
  bool shift_vy = false;        // 8XY6/8XYE shift Vy into Vx, not Vx in place
  bool load_store_inc_i = false; // FX55/FX65 leave I += x+1
  bool jump_vx = false;          // BNNN uses VX (BXNN) instead of V0
  bool vf_reset = false;         // 8XY1/2/3 clear VF
  bool clip_sprites = false;     // DXYN clips at edges instead of wrapping
};

class Chip8 {
public:
  static constexpr std::size_t DISPLAY_WIDTH = 64;
  static constexpr std::size_t DISPLAY_HEIGHT = 32;
  static constexpr std::size_t DISPLAY_SIZE = DISPLAY_WIDTH * DISPLAY_HEIGHT;

  explicit Chip8(Quirks quirks = {});

  // copy rom into memory at 0x200, throws if it won't fit
  void load(std::span<const std::byte> rom);

  void emulate_cycle();

  // tick the 60hz timers, call once per frame (not per instruction)
  void tick_timers();

  bool draw_flag() const { return draw_flag_; }
  void clear_draw_flag() { draw_flag_ = false; }
  std::span<const std::byte> gfx() const { return gfx_; }
  void set_key(std::uint8_t key, bool pressed);

  // buzzer is on while the sound timer runs
  bool sound_active() const { return st_ > 0; }

private:
  // skip instructions step over the next opcode when the condition holds
  void skip_if(bool condition) { pc_ += condition ? 4 : 2; }

  static constexpr std::size_t MEMORY_SIZE = 4096;
  static constexpr std::size_t NUM_REGISTERS = 16;
  static constexpr std::size_t STACK_SIZE = 16;
  static constexpr std::size_t NUM_KEYS = 16;
  static constexpr std::uint16_t ROM_START = 0x200;

  std::array<std::uint16_t, STACK_SIZE> stack_{};
  std::uint8_t sp_{};

  std::bitset<NUM_KEYS> keys_;

  std::array<std::byte, DISPLAY_SIZE> gfx_{};
  std::array<std::byte, MEMORY_SIZE> memory_{};

  std::array<std::uint8_t, NUM_REGISTERS> v_{};
  std::uint16_t i_{};
  std::uint16_t pc_{ROM_START};

  std::uint8_t dt_{};
  std::uint8_t st_{};

  bool draw_flag_{};

  Quirks quirks_;
  std::mt19937 rng_{std::random_device{}()};

  static constexpr std::array<std::uint8_t, 80> fontset_ = {
      0xF0, 0x90, 0x90, 0x90, 0xF0, // 0
      0x20, 0x60, 0x20, 0x20, 0x70, // 1
      0xF0, 0x10, 0xF0, 0x80, 0xF0, // 2
      0xF0, 0x10, 0xF0, 0x10, 0xF0, // 3
      0x90, 0x90, 0xF0, 0x10, 0x10, // 4
      0xF0, 0x80, 0xF0, 0x10, 0xF0, // 5
      0xF0, 0x80, 0xF0, 0x90, 0xF0, // 6
      0xF0, 0x10, 0x20, 0x40, 0x40, // 7
      0xF0, 0x90, 0xF0, 0x90, 0xF0, // 8
      0xF0, 0x90, 0xF0, 0x10, 0xF0, // 9
      0xF0, 0x90, 0xF0, 0x90, 0x90, // A
      0xE0, 0x90, 0xE0, 0x90, 0xE0, // B
      0xF0, 0x80, 0x80, 0x80, 0xF0, // C
      0xE0, 0x90, 0x90, 0x90, 0xE0, // D
      0xF0, 0x80, 0xF0, 0x80, 0xF0, // E
      0xF0, 0x80, 0xF0, 0x80, 0x80  // F
  };
};
