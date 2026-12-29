#include "ui/hostui/ui4_scene_loader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include <rex/logging.h>

#include "ui/hostui/fh1_archive.h"

namespace pinyon_shift::hostui {
namespace {

constexpr std::string_view kHorizonPrefix = "game:\\media\\ui\\textures\\horizon\\";
constexpr uint32_t kBgfAttrMask = 0x07FFFFFFu;
constexpr uint32_t kBgfMaxItems = 8192u;
constexpr uint32_t kBgfMaxProps = 512u;

// Verified BGF attribute hashes: h = (h + int8(c)) * 65599 (low 27 bits).
constexpr uint32_t kHashPosX = 0x027C230Du;
constexpr uint32_t kHashPosY = 0x027D234Cu;
constexpr uint32_t kHashPosZ = 0x027E238Bu;
constexpr uint32_t kHashRotX = 0x0239EE18u;
constexpr uint32_t kHashRotY = 0x023AEE57u;
constexpr uint32_t kHashRotZ = 0x023BEE96u;
constexpr uint32_t kHashScaleX = 0x0465440Cu;
constexpr uint32_t kHashScaleY = 0x0466444Bu;
constexpr uint32_t kHashScaleZ = 0x0467448Au;
constexpr uint32_t kHashPivotX = 0x07811834u;
constexpr uint32_t kHashPivotY = 0x07821873u;
constexpr uint32_t kHashPivotZ = 0x078318B2u;
constexpr uint32_t kHashOpacity = 0x0191C315u;
constexpr uint32_t kHashDiffuseR = 0x015B085Au;
constexpr uint32_t kHashDiffuseG = 0x015005A5u;
constexpr uint32_t kHashDiffuseB = 0x014B046Au;
constexpr uint32_t kHashDiffuseA = 0x014A042Bu;
constexpr uint32_t kHashTextR = 0x04E9F186u;
constexpr uint32_t kHashTextG = 0x04DEEED1u;
constexpr uint32_t kHashTextB = 0x04D9ED96u;
constexpr uint32_t kHashTextA = 0x04D8ED57u;

class BeReader {
 public:
  explicit BeReader(std::span<const uint8_t> data) : data_(data) {}
  size_t pos() const { return pos_; }
  size_t size() const { return data_.size(); }
  bool ok() const { return ok_; }

  bool Skip(size_t n) {
    if (!ok_ || n > data_.size() - pos_) {
      ok_ = false;
      return false;
    }
    pos_ += n;
    return true;
  }

  bool Seek(size_t offset) {
    if (offset > data_.size()) {
      ok_ = false;
      return false;
    }
    pos_ = offset;
    return true;
  }

  uint8_t ReadU8() {
    if (!ok_ || pos_ >= data_.size()) {
      ok_ = false;
      return 0;
    }
    return data_[pos_++];
  }

  uint32_t ReadU32() {
    if (!ok_ || data_.size() - pos_ < 4) {
      ok_ = false;
      return 0;
    }
    const uint32_t v = (uint32_t(data_[pos_]) << 24) | (uint32_t(data_[pos_ + 1]) << 16) |
                       (uint32_t(data_[pos_ + 2]) << 8) | uint32_t(data_[pos_ + 3]);
    pos_ += 4;
    return v;
  }

  float ReadF32() {
    const uint32_t u = ReadU32();
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
  }

  std::string ReadString() {
    const uint32_t len = ReadU32();
    if (!ok_ || len > data_.size() - pos_) {
      ok_ = false;
      return {};
    }
    std::string out(reinterpret_cast<const char*>(data_.data() + pos_), len);
    pos_ += len;
    return out;
  }

  bool MatchBytes(std::string_view expected) {
    if (!ok_ || expected.size() > data_.size() - pos_) {
      ok_ = false;
      return false;
    }
    if (std::memcmp(data_.data() + pos_, expected.data(), expected.size()) != 0) {
      ok_ = false;
      return false;
    }
    pos_ += expected.size();
    return true;
  }

 private:
  std::span<const uint8_t> data_;
  size_t pos_ = 0;
  bool ok_ = true;
};

float U32ToF32(uint32_t u) {
  float f = 0.0f;
  std::memcpy(&f, &u, sizeof(f));
  return f;
}

std::string NormalizeHorizonMember(std::string_view raw_path) {
  std::string lower;
  lower.reserve(raw_path.size());
  for (char c : raw_path) {
    if (c == '/') {
      lower.push_back('\\');
    } else if (c >= 'A' && c <= 'Z') {
      lower.push_back(char(c + ('a' - 'A')));
    } else {
      lower.push_back(c);
    }
  }
  if (lower.rfind(kHorizonPrefix, 0) != 0) {
    return {};
  }
  std::string rel = lower.substr(kHorizonPrefix.size());
  const size_t dot = rel.rfind('.');
  if (dot != std::string::npos) {
    rel.resize(dot);
  }
  for (char& c : rel) {
    if (c == '\\') c = '/';
  }
  rel += ".xds";
  return rel;
}

struct ParsedFbfRecord {
  uint32_t kind = 0;
  uint32_t id = 0;
  std::string name;
  Ui4TextSpec text;
  float diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  uint32_t tex_owner = 0;
  Ui4TextureBinding tex;
};

bool ParseFbf(std::span<const uint8_t> data, std::vector<ParsedFbfRecord>& out_records) {
  BeReader r(data);
  const uint32_t version = r.ReadU32();
  const uint32_t count = r.ReadU32();
  if (!r.ok() || (version != 1006u && version != 1007u && version != 1008u)) {
    return false;
  }
  if (count > data.size() / 12u) {
    return false;
  }
  out_records.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    ParsedFbfRecord rec;
    rec.kind = r.ReadU32();
    rec.id = r.ReadU32();
    rec.name = r.ReadString();
    switch (rec.kind) {
      case 0:  // group
        break;
      case 1: {  // text
        r.Skip(4);
        (void)r.ReadString();
        (void)r.ReadString();
        r.Skip(8);
        rec.text.font = r.ReadString();
        rec.text.size = r.ReadU32();
        rec.text.horz_align = r.ReadU32();
        rec.text.vert_align = r.ReadU32();
        r.Skip(20);  // mode + 4 floats
        r.Skip(1);   // wordwrap byte
        if (version >= 1008u) {
          rec.text.box_width = r.ReadF32();
        }
        if (version >= 1007u) {
          const uint8_t ext = r.ReadU8();
          if (ext != 0) r.Skip(59);
        }
        break;
      }
      case 2:  // camera
        r.Skip(64);
        break;
      case 3:  // layer
        r.Skip(24);
        break;
      case 4:  // model
        r.Skip(8);
        break;
      case 5: {  // material
        for (int c = 0; c < 4; ++c) rec.diffuse[c] = r.ReadF32();
        r.Skip(104 - 16);
        break;
      }
      case 6:  // light
        r.Skip(104);
        break;
      case 7: {  // texture
        rec.tex_owner = r.ReadU32();
        const std::string path = r.ReadString();
        rec.tex.horizon_member = NormalizeHorizonMember(path);
        r.Skip(64);  // 4x4 matrix
        rec.tex.uv_rot = r.ReadF32();
        rec.tex.u_off = r.ReadF32();
        rec.tex.v_off = r.ReadF32();
        rec.tex.u_scale = r.ReadF32();
        rec.tex.v_scale = r.ReadF32();
        rec.tex.u_piv = r.ReadF32();
        rec.tex.v_piv = r.ReadF32();
        rec.tex.mapping_mode = r.ReadU32();
        rec.tex.color_op = r.ReadU32();
        r.Skip(8);  // COLORARG1, COLORARG2
        rec.tex.addr_u = r.ReadU32();
        rec.tex.addr_v = r.ReadU32();
        break;
      }
      default:
        return false;
    }
    if (!r.ok()) return false;
    out_records.push_back(std::move(rec));
  }
  const uint32_t geom_count = r.ReadU32();
  const uint32_t extra_bytes = r.ReadU32();
  const uint32_t gpu_bytes = r.ReadU32();
  if (!r.ok()) return false;
  if (!r.Skip(size_t(geom_count) * 96u + size_t(extra_bytes) + size_t(gpu_bytes))) {
    return false;
  }
  return r.pos() == r.size();
}

struct BgfItem {
  uint32_t parent = 0xFFFFFFFFu;
  uint32_t value = 0;
  uint8_t kind = 0;
  std::vector<std::pair<uint32_t, uint32_t>> props;
};

bool ParseBgfItems(std::span<const uint8_t> data, std::vector<BgfItem>& out_items) {
  if (data.size() < 0x8C) return false;
  BeReader r(data);
  if (!r.Seek(6) || !r.MatchBytes("AnarkBGF")) return false;
  if (!r.Seek(0x3C)) return false;
  const uint32_t id_count = r.ReadU32();
  if (!r.Seek(0x88)) return false;
  const uint32_t id_bytes = r.ReadU32();
  if (!r.ok() || id_bytes > data.size() - r.pos()) return false;
  const size_t id_end = r.pos() + id_bytes;
  for (uint32_t i = 0; i < id_count; ++i) {
    const uint32_t slen = r.ReadU32();
    if (!r.Skip(slen)) return false;
  }
  if (!r.ok() || r.pos() != id_end) return false;

  const uint32_t sec_bytes = r.ReadU32();
  if (!r.ok() || sec_bytes == 0 || sec_bytes > data.size() - r.pos()) return false;
  const size_t sec_end = r.pos() + sec_bytes;
  while (r.pos() < sec_end) {
    if (out_items.size() >= kBgfMaxItems) return false;
    BgfItem it;
    (void)r.ReadU32();  // name hash
    it.parent = r.ReadU32();
    it.value = r.ReadU32();
    it.kind = r.ReadU8();
    const uint8_t flags = r.ReadU8();
    if (flags & 0x04u) r.Skip(5);
    const uint32_t pcount = r.ReadU32();
    if (!r.ok() || pcount > kBgfMaxProps) return false;
    it.props.reserve(pcount);
    for (uint32_t p = 0; p < pcount; ++p) {
      const uint32_t tag = r.ReadU32();
      const uint32_t val = r.ReadU32();
      it.props.emplace_back(tag, val);
    }
    if (!r.ok() || r.pos() > sec_end) return false;
    out_items.push_back(std::move(it));
  }
  return r.pos() == sec_end;
}

int32_t FindChildByName(const Ui4Scene& scene, int32_t parent, std::string_view name) {
  for (size_t i = 0; i < scene.nodes.size(); ++i) {
    if (scene.nodes[i].parent == parent && scene.nodes[i].name == name) {
      return int32_t(i);
    }
  }
  return -1;
}

void ResolveNamedWidgets(Ui4Scene& scene) {
  int32_t layer_idx = -1;
  for (size_t i = 0; i < scene.nodes.size(); ++i) {
    if (scene.nodes[i].kind == 3u) {
      layer_idx = int32_t(i);
      break;
    }
  }
  if (layer_idx < 0) return;

  scene.blade_idx = FindChildByName(scene, layer_idx, "Group_BLADE");
  if (scene.blade_idx >= 0) {
    scene.title_tape_idx = FindChildByName(scene, scene.blade_idx, "TitleTape");
    if (scene.title_tape_idx >= 0) {
      const int32_t g = FindChildByName(scene, scene.title_tape_idx, "Group");
      const int32_t tg = g >= 0 ? g : scene.title_tape_idx;
      scene.title_text_idx = FindChildByName(scene, tg, "TitleTapeText");
      scene.title_clipon_idx = FindChildByName(scene, tg, "Clipon");
      scene.title_clipon2_idx = FindChildByName(scene, tg, "Clipon_2");
      scene.title_dirt_idx = FindChildByName(scene, tg, "Dirt_Tile");
      scene.title_smudge_idx = FindChildByName(scene, tg, "Smudge_Tape");
      scene.title_crisp_idx = FindChildByName(scene, tg, "Crisp_Tape");
    }

    const int32_t menu_idx = FindChildByName(scene, scene.blade_idx, "Group_MENU");
    const int32_t list_idx =
        menu_idx >= 0 ? FindChildByName(scene, menu_idx, "LIST_SPINNER") : -1;
    if (list_idx >= 0) {
      const int32_t items_idx = FindChildByName(scene, list_idx, "Group_Items");
      if (items_idx >= 0) {
        for (size_t r = 0; r < Ui4Scene::kMaxSpinnerSlots; ++r) {
          const std::string row_name =
              r == 0 ? "DIFFICULTY_SPINNER_ITEM"
                     : ("DIFFICULTY_SPINNER_ITEM" + std::to_string(r + 1));
          const int32_t row_idx = FindChildByName(scene, items_idx, row_name);
          if (row_idx < 0) continue;
          Ui4SpinnerSlot slot;
          slot.root = row_idx;
          const int32_t rg = FindChildByName(scene, row_idx, "Group");
          if (rg >= 0) {
            slot.label = FindChildByName(scene, rg, "Text_Label");
            slot.current = FindChildByName(scene, rg, "Text_Current");
            slot.percent = FindChildByName(scene, rg, "Text_Percent");
            const int32_t arrows = FindChildByName(scene, rg, "ARROWS");
            if (arrows >= 0) {
              const int32_t ap = FindChildByName(scene, arrows, "BUTTON_ARROW_PREV");
              const int32_t an = FindChildByName(scene, arrows, "BUTTON_ARROW_NEXT");
              if (ap >= 0) slot.arrow_prev_quad = FindChildByName(scene, ap, "Front_Body");
              if (an >= 0) slot.arrow_next_quad = FindChildByName(scene, an, "Front_Body");
            }
            const int32_t sel = FindChildByName(scene, rg, "SELECTION_BAR");
            if (sel >= 0) {
              slot.sel_left = FindChildByName(scene, sel, "Pill_left");
              slot.sel_right = FindChildByName(scene, sel, "Pill_right");
            }
          }
          const int32_t empty_outer = FindChildByName(scene, row_idx, "EMPTY_BAR");
          if (empty_outer >= 0) {
            const int32_t empty_inner = FindChildByName(scene, empty_outer, "Empty_BAR");
            const int32_t eg = empty_inner >= 0 ? empty_inner : empty_outer;
            slot.empty_left = FindChildByName(scene, eg, "Pill_left");
            slot.empty_right = FindChildByName(scene, eg, "Pill_right");
          }
          scene.spinner_slots.push_back(slot);
        }
      }
      scene.nav_idx = FindChildByName(scene, list_idx, "NAV_POSITION_INDICATOR");
      if (scene.nav_idx >= 0) {
        const int32_t ng = FindChildByName(scene, scene.nav_idx, "Group");
        if (ng >= 0) {
          const int32_t ptr = FindChildByName(scene, ng, "POINTER");
          if (ptr >= 0) {
            scene.nav_pointer_idx = FindChildByName(scene, ptr, "Rectangle");
            if (scene.nav_pointer_idx >= 0) {
              scene.nav_pointer_spec_idx =
                  FindChildByName(scene, scene.nav_pointer_idx, "specular");
            }
          }
          const int32_t win = FindChildByName(scene, ng, "WINDOW_SIZE");
          if (win >= 0) {
            scene.nav_rail_mid_idx = FindChildByName(scene, win, "Bar_right_middle");
            scene.nav_rail_lcap_idx = FindChildByName(scene, win, "Bar_left_cap");
            scene.nav_rail_rcap_idx = FindChildByName(scene, win, "Bar_right_cap");
          }
        }
      }
    }

    scene.desc_group_idx = FindChildByName(scene, scene.blade_idx, "Group_DESCRIPTION");
    if (scene.desc_group_idx >= 0) {
      scene.desc_title_idx = FindChildByName(scene, scene.desc_group_idx, "TEXT_TITLE");
      scene.desc_body_idx = FindChildByName(scene, scene.desc_group_idx, "TEXT_DESCRIPTION");
      const int32_t sg = FindChildByName(scene, scene.desc_group_idx, "Group_SIX_GRID_TITLE");
      if (sg >= 0) {
        scene.desc_clipon_idx = FindChildByName(scene, sg, "Clipon");
        scene.desc_pill_idx = FindChildByName(scene, sg, "Pill02");
      }
      const int32_t ng =
          FindChildByName(scene, scene.desc_group_idx, "Group_NINE_GRID_DESCRIPTION");
      if (ng >= 0) {
        scene.desc_panel_idx = FindChildByName(scene, ng, "Panel01");
      }
    }
    scene.bg_noise_idx = FindChildByName(scene, scene.blade_idx, "BG_Noise");
  }

  scene.footer_idx = FindChildByName(scene, layer_idx, "Group_FOOTER");
  if (scene.footer_idx >= 0) {
    const int32_t bar = FindChildByName(scene, scene.footer_idx, "ButtonBar");
    const int32_t btns = bar >= 0 ? FindChildByName(scene, bar, "Buttons") : -1;
    if (btns >= 0) {
      for (size_t i = 0; i < Ui4Scene::kMaxHelpSlots; ++i) {
        const int32_t hb = FindChildByName(scene, btns, "HelpButton" + std::to_string(i));
        if (hb < 0) continue;
        const int32_t lm = FindChildByName(scene, hb, "LeftMarker");
        const int32_t g = lm >= 0 ? lm : hb;
        Ui4HelpSlot hs;
        hs.root = hb;
        hs.logo = FindChildByName(scene, g, "BUTTON_LOGO");
        hs.text = FindChildByName(scene, g, "Text_BUTTON");
        hs.pin = FindChildByName(scene, g, "Pill_Pin");
        hs.pill = FindChildByName(scene, g, "Pill");
        scene.help_slots.push_back(hs);
      }
    }
  }
}

void SampleRgbaBilinear(const RgbaImage& img, float u, float v, uint32_t addr_u, uint32_t addr_v,
                        float out_rgba[4]) {
  auto resolve = [](float coord, uint32_t addr, bool& out_border) -> float {
    if (addr == 0u) {  // WRAP
      float f = coord - std::floor(coord);
      return f;
    }
    if (addr == 1u) {  // MIRROR
      float m = std::fmod(std::fabs(coord), 2.0f);
      return m > 1.0f ? (2.0f - m) : m;
    }
    // UI4 CLAMP uses BORDERCOLOR=0 outside [0, 1] so clipped pills/panels fade cleanly.
    if (coord < 0.0f || coord > 1.0f) {
      out_border = true;
      return 0.0f;
    }
    return coord;
  };
  bool border = false;
  const float su = resolve(u, addr_u, border);
  const float sv = resolve(v, addr_v, border);
  if (border || img.width == 0 || img.height == 0) {
    out_rgba[0] = out_rgba[1] = out_rgba[2] = out_rgba[3] = 0.0f;
    return;
  }
  const float fx = su * float(img.width - 1);
  const float fy = sv * float(img.height - 1);
  const int x0 = std::clamp(int(std::floor(fx)), 0, int(img.width) - 1);
  const int y0 = std::clamp(int(std::floor(fy)), 0, int(img.height) - 1);
  const int x1 = std::min(x0 + 1, int(img.width) - 1);
  const int y1 = std::min(y0 + 1, int(img.height) - 1);
  const float tx = fx - float(x0);
  const float ty = fy - float(y0);
  const auto fetch = [&](int x, int y, int c) -> float {
    return float(img.rgba[(size_t(y) * img.width + size_t(x)) * 4u + size_t(c)]) * (1.0f / 255.0f);
  };
  for (int c = 0; c < 4; ++c) {
    const float a = fetch(x0, y0, c) * (1.0f - tx) + fetch(x1, y0, c) * tx;
    const float b = fetch(x0, y1, c) * (1.0f - tx) + fetch(x1, y1, c) * tx;
    out_rgba[c] = a * (1.0f - ty) + b * ty;
  }
}

void ApplyUvTransform(const Ui4TextureBinding& tb, float u_scale_override, float u_off_override,
                      float v_scale_override, float v_off_override, float u, float v, float& out_u,
                      float& out_v) {
  // Handle negative-scale UV mirroring (e.g. OPT_BAR_ARROW right arrow:
  // u_scale=-1.0, u_off=-1.0 -> mirror across [0,1]).
  if (u_scale_override < 0.0f && std::fabs(u_off_override + 1.0f) < 1e-3f) {
    out_u = (1.0f - u) * std::fabs(u_scale_override);
  } else {
    out_u = (u - tb.u_piv) * u_scale_override + u_off_override + tb.u_piv;
  }
  if (v_scale_override < 0.0f && std::fabs(v_off_override + 1.0f) < 1e-3f) {
    out_v = (1.0f - v) * std::fabs(v_scale_override);
  } else {
    out_v = (v - tb.v_piv) * v_scale_override + v_off_override + tb.v_piv;
  }
}

}  // namespace

Affine2D Affine2D::Rotate(float radians) {
  const float c = std::cos(radians);
  const float s = std::sin(radians);
  return {c, -s, 0.0f, s, c, 0.0f};
}

Affine2D Affine2D::Multiply(const Affine2D& a, const Affine2D& b) {
  return {
      a.m00 * b.m00 + a.m01 * b.m10,
      a.m00 * b.m01 + a.m01 * b.m11,
      a.m00 * b.tx + a.m01 * b.ty + a.tx,
      a.m10 * b.m00 + a.m11 * b.m10,
      a.m10 * b.m01 + a.m11 * b.m11,
      a.m10 * b.tx + a.m11 * b.ty + a.ty,
  };
}

void Affine2D::TransformPoint(float x, float y, float& out_x, float& out_y) const {
  out_x = m00 * x + m01 * y + tx;
  out_y = m10 * x + m11 * y + ty;
}

std::optional<Ui4Scene> LoadUi4SceneFromBuffers(std::span<const uint8_t> fbf,
                                                std::span<const uint8_t> bsg,
                                                std::span<const uint8_t> bgf,
                                                bool apply_bgf_sync) {
  std::vector<ParsedFbfRecord> fbf_records;
  if (!ParseFbf(fbf, fbf_records)) {
    return std::nullopt;
  }

  // Parse BSG header + 96-byte nodes.
  if (bsg.size() < 48) return std::nullopt;
  BeReader br(bsg);
  if (!br.MatchBytes(std::string_view("\x01\x04\x00\x00", 4))) return std::nullopt;
  if (br.ReadU32() != 24u) return std::nullopt;
  if (!br.MatchBytes("FGBkranA")) return std::nullopt;
  if (br.ReadU32() != 2u) return std::nullopt;
  if (!br.Seek(32)) return std::nullopt;
  const uint32_t declared = br.ReadU32();
  const uint32_t node_count = br.ReadU32();
  const uint32_t pool_count = br.ReadU32();
  const uint32_t node_bytes = br.ReadU32();
  if (!br.ok() || declared != 8u || node_bytes != node_count * 96u) return std::nullopt;
  if (48u + size_t(node_bytes) + 4u + size_t(pool_count) * 5u != bsg.size()) return std::nullopt;

  Ui4Scene scene;
  scene.bgf_pivot_synced = apply_bgf_sync;

  std::unordered_map<uint32_t, size_t> fbf_by_id;
  std::unordered_map<uint32_t, int32_t> mat_idx_by_id;
  for (size_t i = 0; i < fbf_records.size(); ++i) {
    fbf_by_id[fbf_records[i].id] = i;
    if (fbf_records[i].kind == 5u) {
      Ui4Material m;
      m.id = fbf_records[i].id;
      m.name = fbf_records[i].name;
      std::copy(std::begin(fbf_records[i].diffuse), std::end(fbf_records[i].diffuse), m.diffuse);
      mat_idx_by_id[m.id] = int32_t(scene.materials.size());
      scene.materials.push_back(std::move(m));
    }
  }
  for (const auto& rec : fbf_records) {
    if (rec.kind == 7u) {
      auto it = mat_idx_by_id.find(rec.tex_owner);
      if (it != mat_idx_by_id.end()) {
        scene.materials[size_t(it->second)].textures.push_back(rec.tex);
      }
    }
  }

  scene.nodes.reserve(node_count);
  std::unordered_map<uint32_t, int32_t> node_idx_by_id;
  for (uint32_t i = 0; i < node_count; ++i) {
    br.Seek(48u + size_t(i) * 96u);
    const uint32_t parent = br.ReadU32();
    const uint32_t oid = br.ReadU32();
    (void)br.ReadU32();
    if (parent != 0xFFFFFFFFu && parent >= i) return std::nullopt;
    auto fit = fbf_by_id.find(oid);
    if (fit == fbf_by_id.end()) return std::nullopt;
    const ParsedFbfRecord& frec = fbf_records[fit->second];
    Ui4Node node;
    node.parent = parent == 0xFFFFFFFFu ? -1 : int32_t(parent);
    node.id = oid;
    node.kind = frec.kind;
    node.name = frec.name;
    for (int k = 0; k < 3; ++k) node.pos[k] = br.ReadF32();
    for (int k = 0; k < 3; ++k) node.rot[k] = br.ReadF32();
    for (int k = 0; k < 3; ++k) node.scale[k] = br.ReadF32();
    for (int k = 0; k < 3; ++k) node.pivot[k] = br.ReadF32();
    for (int k = 0; k < 3; ++k) node.bounds_min[k] = br.ReadF32();
    for (int k = 0; k < 3; ++k) node.bounds_max[k] = br.ReadF32();
    node.opacity = br.ReadF32();
    if (frec.kind == 1u) {
      node.text = frec.text;
    }
    node_idx_by_id[oid] = int32_t(scene.nodes.size());
    scene.nodes.push_back(std::move(node));
  }

  // Parse BGF items to bind model->material and apply authoritative BGF
  // transforms/pivots/colors/opacity over stale BSG fields (RE-05).
  std::vector<BgfItem> items;
  if (!bgf.empty() && ParseBgfItems(bgf, items)) {
    for (const BgfItem& it : items) {
      if (it.kind == 5u && it.parent < items.size() && items[it.parent].kind == 1u) {
        const auto nit = node_idx_by_id.find(items[it.parent].value);
        const auto mit = mat_idx_by_id.find(it.value);
        if (nit != node_idx_by_id.end() && mit != mat_idx_by_id.end()) {
          scene.nodes[size_t(nit->second)].material_index = mit->second;
        }
      }
      if (!apply_bgf_sync) continue;
      if (it.kind == 1u) {
        const auto nit = node_idx_by_id.find(it.value);
        if (nit == node_idx_by_id.end()) continue;
        Ui4Node& node = scene.nodes[size_t(nit->second)];
        for (const auto& [tag, raw] : it.props) {
          const float v = U32ToF32(raw);
          switch (tag & kBgfAttrMask) {
            case kHashPosX: node.pos[0] = v; break;
            case kHashPosY: node.pos[1] = v; break;
            case kHashPosZ: node.pos[2] = v; break;
            case kHashRotX: node.rot[0] = v; break;
            case kHashRotY: node.rot[1] = v; break;
            case kHashRotZ: node.rot[2] = v; break;
            case kHashScaleX: node.scale[0] = v; break;
            case kHashScaleY: node.scale[1] = v; break;
            case kHashScaleZ: node.scale[2] = v; break;
            case kHashPivotX: node.pivot[0] = v; break;
            case kHashPivotY: node.pivot[1] = v; break;
            case kHashPivotZ: node.pivot[2] = v; break;
            case kHashOpacity: node.opacity = std::clamp(v * 0.01f, 0.0f, 1.0f); break;
            default: break;
          }
        }
      } else if (it.kind == 4u) {
        const auto nit = node_idx_by_id.find(it.value);
        if (nit == node_idx_by_id.end() || !scene.nodes[size_t(nit->second)].text) continue;
        Ui4Node& node = scene.nodes[size_t(nit->second)];
        for (const auto& [tag, raw] : it.props) {
          const float v = U32ToF32(raw);
          switch (tag & kBgfAttrMask) {
            case kHashPosX: node.pos[0] = v; break;
            case kHashPosY: node.pos[1] = v; break;
            case kHashPosZ: node.pos[2] = v; break;
            case kHashOpacity: node.opacity = std::clamp(v * 0.01f, 0.0f, 1.0f); break;
            case kHashTextR: node.text->color[0] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashTextG: node.text->color[1] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashTextB: node.text->color[2] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashTextA: node.text->color[3] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            default: break;
          }
        }
      } else if (it.kind == 5u) {
        const auto mit = mat_idx_by_id.find(it.value);
        if (mit == mat_idx_by_id.end()) continue;
        Ui4Material& mat = scene.materials[size_t(mit->second)];
        for (const auto& [tag, raw] : it.props) {
          const float v = U32ToF32(raw);
          switch (tag & kBgfAttrMask) {
            case kHashDiffuseR: mat.diffuse[0] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashDiffuseG: mat.diffuse[1] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashDiffuseB: mat.diffuse[2] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            case kHashDiffuseA: mat.diffuse[3] = std::clamp(v / 255.0f, 0.0f, 1.0f); break;
            default: break;
          }
        }
      }
    }
  }

  ResolveNamedWidgets(scene);
  return scene;
}

std::optional<Ui4Scene> LoadUi4Scene(const Fh1Archive& ui_archive, std::string_view scene_stem) {
  const std::string base = "Scenes/ui4/" + std::string(scene_stem);
  const auto fbf = ui_archive.Read(base + ".fbf");
  const auto bsg = ui_archive.Read(base + ".bsg");
  const auto bgf = ui_archive.Read(base + ".bgf");
  if (!fbf || !bsg || !bgf) {
    REXLOG_WARN("UI4 scene loader: missing member(s) for {}", base);
    return std::nullopt;
  }
  return LoadUi4SceneFromBuffers(*fbf, *bsg, *bgf, true);
}

Affine2D ComputeNodeWorldMatrix(const Ui4Scene& scene, int32_t node_idx,
                                std::span<const Ui4LocalOverride> overrides) {
  if (node_idx < 0 || size_t(node_idx) >= scene.nodes.size()) {
    return Affine2D::Identity();
  }
  std::array<int32_t, 64> chain{};
  size_t depth = 0;
  int32_t cur = node_idx;
  while (cur >= 0 && size_t(cur) < scene.nodes.size() && depth < chain.size()) {
    chain[depth++] = cur;
    cur = scene.nodes[size_t(cur)].parent;
  }
  Affine2D m = Affine2D::Identity();
  for (size_t i = depth; i > 0; --i) {
    const int32_t idx = chain[i - 1];
    const Ui4Node& n = scene.nodes[size_t(idx)];
    float px = n.pos[0];
    float py = n.pos[1];
    float sx = n.scale[0];
    float sy = n.scale[1];
    if (size_t(idx) < overrides.size() && overrides[size_t(idx)].active) {
      px += overrides[size_t(idx)].dx;
      py += overrides[size_t(idx)].dy;
      sx *= overrides[size_t(idx)].sx;
      sy *= overrides[size_t(idx)].sy;
    }
    const Affine2D local = Affine2D::Multiply(
        Affine2D::Multiply(Affine2D::Translate(px, py), Affine2D::Rotate(n.rot[2])),
        Affine2D::Multiply(Affine2D::Scale(sx, sy),
                           Affine2D::Translate(-n.pivot[0], -n.pivot[1])));
    m = Affine2D::Multiply(m, local);
  }
  return m;
}

std::optional<BakedUi4Texture> BakeUi4MaterialTexture(const Ui4Material& mat,
                                                      const Fh1Archive& horizon_archive) {
  if (mat.textures.empty()) {
    return std::nullopt;
  }
  auto decode = [&](const Ui4TextureBinding& tb) -> std::optional<RgbaImage> {
    if (tb.horizon_member.empty()) return std::nullopt;
    auto bytes = horizon_archive.Read(tb.horizon_member);
    if (!bytes) return std::nullopt;
    return DecodeXds(*bytes);
  };

  const Ui4TextureBinding& t0 = mat.textures[0];
  const auto img0 = decode(t0);
  if (!img0 || img0->width == 0 || img0->height == 0) {
    return std::nullopt;
  }

  BakedUi4Texture out;
  if (mat.textures.size() == 1u) {
    const bool identity_uv = std::fabs(t0.u_off) < 1e-4f && std::fabs(t0.v_off) < 1e-4f &&
                             std::fabs(t0.u_scale - 1.0f) < 1e-4f &&
                             std::fabs(t0.v_scale - 1.0f) < 1e-4f &&
                             std::fabs(t0.u_piv) < 1e-4f && std::fabs(t0.v_piv) < 1e-4f;
    if (identity_uv) {
      out.image = *img0;
      return out;
    }
    const uint32_t w = std::min(img0->width, 512u);
    const uint32_t h = std::min(img0->height, 512u);
    out.image.width = w;
    out.image.height = h;
    out.image.rgba.resize(size_t(w) * size_t(h) * 4u);
    for (uint32_t y = 0; y < h; ++y) {
      const float v = float(y) / float(std::max(1u, h - 1u));
      for (uint32_t x = 0; x < w; ++x) {
        const float u = float(x) / float(std::max(1u, w - 1u));
        float su = 0.0f, sv = 0.0f;
        ApplyUvTransform(t0, t0.u_scale, t0.u_off, t0.v_scale, t0.v_off, u, v, su, sv);
        float c[4]{};
        SampleRgbaBilinear(*img0, su, sv, t0.addr_u, t0.addr_v, c);
        uint8_t* dst = &out.image.rgba[(size_t(y) * w + size_t(x)) * 4u];
        for (int k = 0; k < 4; ++k) {
          dst[k] = uint8_t(std::clamp(c[k], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
      }
    }
    return out;
  }

  // Two-texture material (RE-05 two-texture horizontal pre-crop or mask blend).
  const Ui4TextureBinding& t1 = mat.textures[1];
  const auto img1 = decode(t1);
  if (!img1 || img1->width == 0 || img1->height == 0) {
    out.image = *img0;
    return out;
  }

  float u0_scale = t0.u_scale;
  float u0_off = t0.u_off;
  float v0_scale = t0.v_scale;
  float v0_off = t0.v_off;
  float u1_scale = t1.u_scale;
  float u1_off = t1.u_off;
  float v1_scale = t1.v_scale;
  float v1_off = t1.v_off;
  const bool two_tex_crop = t0.addr_u != 0u && t0.addr_v != 0u &&
                            std::fabs(t1.u_off) < 1e-4f && std::fabs(t1.v_off) < 1e-4f &&
                            std::fabs(t0.u_off) < 0.99f && std::fabs(t0.v_off) < 0.99f;
  if (two_tex_crop) {
    const float sx = std::max(0.05f, 1.0f - std::fabs(t0.u_off));
    const float sy = std::max(0.05f, 1.0f - std::fabs(t0.v_off));
    out.crop_scale_x = sx;
    out.crop_tx = -50.0f * t0.u_off;
    out.crop_scale_y = sy;
    out.crop_ty = -50.0f * t0.v_off;
    u0_scale = t0.u_scale * sx;
    u0_off = std::fabs(t0.u_off);
    v0_scale = t0.v_scale * sy;
    v0_off = std::fabs(t0.v_off);
    u1_scale = t1.u_scale * sx;
    u1_off = 0.0f;
    v1_scale = t1.v_scale * sy;
    v1_off = 0.0f;
  }

  const uint32_t w = std::clamp(std::max(img0->width, img1->width), 64u, 512u);
  const uint32_t h = std::clamp(std::max(img0->height, img1->height), 64u, 256u);
  out.image.width = w;
  out.image.height = h;
  out.image.rgba.resize(size_t(w) * size_t(h) * 4u);
  for (uint32_t y = 0; y < h; ++y) {
    const float v = float(y) / float(std::max(1u, h - 1u));
    for (uint32_t x = 0; x < w; ++x) {
      const float u = float(x) / float(std::max(1u, w - 1u));
      float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
      ApplyUvTransform(t0, u0_scale, u0_off, v0_scale, v0_off, u, v, u0, v0);
      ApplyUvTransform(t1, u1_scale, u1_off, v1_scale, v1_off, u, v, u1, v1);
      float c0[4]{};
      float c1[4]{};
      SampleRgbaBilinear(*img0, u0, v0, t0.addr_u, t0.addr_v, c0);
      SampleRgbaBilinear(*img1, u1, v1, t1.addr_u, t1.addr_v, c1);
      uint8_t* dst = &out.image.rgba[(size_t(y) * w + size_t(x)) * 4u];
      for (int k = 0; k < 4; ++k) {
        dst[k] = uint8_t(std::clamp(c0[k] * c1[k], 0.0f, 1.0f) * 255.0f + 0.5f);
      }
    }
  }
  return out;
}

}  // namespace pinyon_shift::hostui
