#include "chip8.h"
#include <algorithm>
#include <fstream>
#include <print>
#include <stdexcept>

Chip8::Chip8(Quirks quirks) : quirks_{quirks} {
  std::ranges::transform(fontset_, memory_.begin(),
                         [](std::uint8_t b) { return std::byte{b}; });
}

std::vector<std::byte> load_rom(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("Failed to open ROM: " + path.string());
  }
  std::vector<std::byte> rom(std::filesystem::file_size(path));
  file.read(reinterpret_cast<char *>(rom.data()),
            static_cast<std::streamsize>(rom.size()));
  return rom;
}

void Chip8::set_key(std::uint8_t key, bool pressed) {
  keys_.set(key, pressed);
}

void Chip8::load(std::span<const std::byte> rom) {
  if (rom.size() > memory_.size() - ROM_START) {
    throw std::runtime_error("ROM too large to fit in memory");
  }
  std::ranges::copy(rom, memory_.begin() + ROM_START);
}

void Chip8::tick_timers() {
  if (dt_ > 0) {
    --dt_;
  }
  if (st_ > 0) {
    --st_;
  }
}

void Chip8::emulate_cycle() {
  const std::uint16_t opcode =
      (std::to_integer<std::uint16_t>(memory_[pc_]) << 8) |
      std::to_integer<std::uint16_t>(memory_[pc_ + 1]);

  // operand fields
  const std::uint8_t x = (opcode & 0x0F00) >> 8;
  const std::uint8_t y = (opcode & 0x00F0) >> 4;
  const std::uint8_t n = opcode & 0x000F;
  const std::uint8_t nn = opcode & 0x00FF;
  const std::uint16_t nnn = opcode & 0x0FFF;

  switch (opcode & 0xF000) {
  case 0x0000:
    switch (opcode) {
    case 0x00E0: // CLS
      gfx_.fill(std::byte{0});
      draw_flag_ = true;
      pc_ += 2;
      break;
    case 0x00EE: // RET
      --sp_;
      pc_ = stack_[sp_];
      pc_ += 2;
      break;
    default:
      std::println(stderr, "Unknown System (0x00) Opcode: {:#06x}", opcode);
      pc_ += 2;
      break;
    }
    break;

  case 0x1000: // JP addr
    pc_ = nnn;
    break;

  case 0x2000: // CALL addr
    stack_[sp_] = pc_;
    ++sp_;
    pc_ = nnn;
    break;

  case 0x3000: // SE Vx byte
    skip_if(v_[x] == nn);
    break;

  case 0x4000: // SNE Vx byte
    skip_if(v_[x] != nn);
    break;

  case 0x5000: // SE Vx Vy
    skip_if(v_[x] == v_[y]);
    break;

  case 0x9000: // SNE Vx Vy
    skip_if(v_[x] != v_[y]);
    break;

  case 0x6000: // LD Vx byte
    v_[x] = nn;
    pc_ += 2;
    break;

  case 0x7000: // ADD Vx byte
    v_[x] += nn;
    pc_ += 2;
    break;

  case 0x8000: { // logic
    switch (n) {
    case 0x0: // LD Vx Vy
      v_[x] = v_[y];
      break;

    case 0x1: // OR Vx Vy
      v_[x] |= v_[y];
      if (quirks_.vf_reset) {
        v_[0xF] = 0;
      }
      break;

    case 0x2: // AND Vx Vy
      v_[x] &= v_[y];
      if (quirks_.vf_reset) {
        v_[0xF] = 0;
      }
      break;

    case 0x3: // XOR Vx Vy
      v_[x] ^= v_[y];
      if (quirks_.vf_reset) {
        v_[0xF] = 0;
      }
      break;

    case 0x4: { // ADD Vx Vy
      const int sum = v_[x] + v_[y];
      v_[x] = static_cast<std::uint8_t>(sum);
      v_[0xF] = (sum > 255) ? 1 : 0;
      break;
    }

    case 0x5: { // SUB Vx Vy
      const std::uint8_t flag = (v_[x] > v_[y]) ? 1 : 0;
      v_[x] -= v_[y];
      v_[0xF] = flag;
      break;
    }

    case 0x6: { // SHR Vx {, Vy}
      if (quirks_.shift_vy) {
        v_[x] = v_[y];
      }
      const std::uint8_t flag = v_[x] & 0x1;
      v_[x] >>= 1;
      v_[0xF] = flag;
      break;
    }

    case 0x7: { // SUBN Vx, Vy
      const std::uint8_t flag = (v_[y] > v_[x]) ? 1 : 0;
      v_[x] = v_[y] - v_[x];
      v_[0xF] = flag;
      break;
    }

    case 0xE: { // SHL Vx {, Vy}
      if (quirks_.shift_vy) {
        v_[x] = v_[y];
      }
      const std::uint8_t flag = (v_[x] & 0x80) >> 7;
      v_[x] <<= 1;
      v_[0xF] = flag;
      break;
    }
    }
    pc_ += 2;
    break;
  }

  case 0xA000: // LD I, addr
    i_ = nnn;
    pc_ += 2;
    break;

  case 0xB000: // JP V0, addr (or JP Vx, addr with jump_vx quirk)
    pc_ = nnn + (quirks_.jump_vx ? v_[x] : v_[0]);
    break;

  case 0xC000: { // RND Vx, byte
    std::uniform_int_distribution<int> dist(0, 255);
    v_[x] = dist(rng_) & nn;
    pc_ += 2;
    break;
  }

  case 0xD000: { // DRW Vx, Vy, nibble
    const std::uint8_t origin_x = v_[x];
    const std::uint8_t origin_y = v_[y];
    v_[0xF] = 0;

    // origin always wraps onto the screen; the quirk only decides whether the
    // sprite itself wraps or clips at the edges
    const std::size_t start_x = origin_x % DISPLAY_WIDTH;
    const std::size_t start_y = origin_y % DISPLAY_HEIGHT;

    // sprites are 8 wide, n tall
    for (int row = 0; row < n; ++row) {
      std::uint8_t sprite = std::to_integer<std::uint8_t>(memory_[i_ + row]);
      for (int col = 0; col < 8; ++col) {
        if (!(sprite & (0x80 >> col))) {
          continue;
        }
        const std::size_t px = start_x + col;
        const std::size_t py = start_y + row;
        if (quirks_.clip_sprites && (px >= DISPLAY_WIDTH || py >= DISPLAY_HEIGHT)) {
          continue;
        }
        const std::size_t idx =
            (py % DISPLAY_HEIGHT) * DISPLAY_WIDTH + (px % DISPLAY_WIDTH);
        if (std::to_integer<std::uint8_t>(gfx_[idx])) {
          v_[0xF] = 1;
        }
        gfx_[idx] ^= std::byte{1};
      }
    }
    draw_flag_ = true;
    pc_ += 2;
    break;
  }

  case 0xE000:
    switch (nn) {
    case 0x9E: // SKP Vx
      skip_if(v_[x] < NUM_KEYS && keys_.test(v_[x]));
      break;
    case 0xA1: // SKNP Vx
      skip_if(!(v_[x] < NUM_KEYS && keys_.test(v_[x])));
      break;
    default:
      std::println(stderr, "Unknown 0xE000 opcode: {:#06x}", opcode);
      pc_ += 2;
      break;
    }
    break;

  case 0xF000: {
    switch (nn) {
    case 0x07: // LD Vx, DT
      v_[x] = dt_;
      pc_ += 2;
      break;
    case 0x0A: { // LD Vx, K, halt until a key is pressed
      bool pressed = false;
      for (std::uint8_t key = 0; key < NUM_KEYS; ++key) {
        if (keys_.test(key)) {
          v_[x] = key;
          pressed = true;
          break;
        }
      }
      if (pressed) {
        pc_ += 2;
      }
      break;
    }
    case 0x15: // LD DT, Vx
      dt_ = v_[x];
      pc_ += 2;
      break;
    case 0x18: // LD ST, Vx
      st_ = v_[x];
      pc_ += 2;
      break;
    case 0x1E: // ADD I, Vx
      i_ += v_[x];
      pc_ += 2;
      break;
    case 0x29: // LD F, Vx
      i_ = v_[x] * 5;
      pc_ += 2;
      break;
    case 0x33: // LD B, Vx
      memory_[i_] = std::byte{static_cast<std::uint8_t>(v_[x] / 100)};
      memory_[i_ + 1] = std::byte{static_cast<std::uint8_t>((v_[x] / 10) % 10)};
      memory_[i_ + 2] = std::byte{static_cast<std::uint8_t>(v_[x] % 10)};
      pc_ += 2;
      break;
    case 0x55: // LD [I], Vx
      for (int reg = 0; reg <= x; ++reg) {
        memory_[i_ + reg] = std::byte{v_[reg]};
      }
      if (quirks_.load_store_inc_i) {
        i_ += x + 1;
      }
      pc_ += 2;
      break;
    case 0x65: // LD Vx, [I]
      for (int reg = 0; reg <= x; ++reg) {
        v_[reg] = std::to_integer<std::uint8_t>(memory_[i_ + reg]);
      }
      if (quirks_.load_store_inc_i) {
        i_ += x + 1;
      }
      pc_ += 2;
      break;
    default:
      std::println(stderr, "Unknown 0xF000 opcode: {:#06x}", opcode);
      pc_ += 2;
      break;
    }
    break;
  }

  default:
    std::println(stderr, "Unknown opcode: {:#06x}", opcode);
    pc_ += 2;
    break;
  }
}
