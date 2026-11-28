// The book's composed-portrait cache — the faces the gang page, the
// hire / personnel rows, the drag ghost and the business popup's occupier
// plate share (UX8-07). Moved out of app.cpp's run() lambdas; the cache
// rides the book state (BookState::faces).
//
// Retail has no separate "128x96 body
// card" - every person face is the Heads.dat PORTRAIT bank dword_7AFA00
// (the book init 0x5FDF90 L458-468: 64x64 at 640x480, else 80x80) composed
// by 0x53D690: srand(person id + map+0x16E0), the outfit class from the
// kind byte +0x0A (person_outfit_class below), the head row / feature
// variants from the person's packed appearance +0x24 (bits 0-5 head, 6-7
// hair, 8-10 eyes, 11 nose, 12-14 mouth = Entity::face_bits).
// map+0x16E0 is the section-2 header word +20 (CityGrid::appearance_seed;
// the 0x450F80 load @0x4514E8), passed in as `seed_bias`.
// Recode reductions: persons whose +0x24 the scenario loader does
// not carry (face_bits == 0) keep the id-derived synthetic head / parts;
// the cell is 64 - the recode's book is the 640x480 design space scaled
// up (retail's 80-px bank serves its 800-px layout); the kind-0x0F class
// (econ record +65 for a type-3 home) and the 0x1C/0x1D +0x84 bit-22 arm
// read class 6 / the id parity (no recode source for either flag).
#pragma once

#include <cstdint>
#include <string>

#include "assets/heads/heads.h"
#include "assets/spr/spr.h"
#include "core/entity/entity.h"
#include "game/app_assets.h"
#include "game/ui/book/book_state.h"

namespace goc::game::ui::book {

// Cached composed portrait for a stable seed (entities: id+1; a loaded news
// lead's subject_name: name_seed of the name). nullptr without the heads
// catalog or for an empty composition; the cache keeps the 24 most recent.
const assets::Sprite* cached_portrait(BookState& st, const AppAssets& a,
                                      std::uint32_t seed);
// The 0x53D690 outfit class of a person kind (+0x0A) — the
// table; `id` feeds the 0x1C/0x1D parity arm.
int person_outfit_class(std::uint8_t kind, std::uint32_t id);
// The 0x53D690 appearance of a person (see the file notes).
assets::Appearance person_appearance(const assets::HeadsCatalog& cat,
                                     const core::Entity& e,
                                     std::uint32_t seed_bias = 0);
// The cached portrait of a person (cache key id+1, the drag ghost / popup
// seed convention).
const assets::Sprite* person_portrait(BookState& st, const AppAssets& a,
                                      const core::Entity& e,
                                      std::uint32_t seed_bias = 0);
// The portrait seed bias of the world as it is NOW (the section-2
// header word +20, city+0x16E0; 0 without a grid). Read at use: the shell
// used to capture it once from the boot scene, so every later session's
// faces were seeded with the first scene's word.
std::uint32_t face_seed_bias(const core::World& w);

// The portrait seed of a name with no entity: FNV-1a over the name, low bit
// set. Its one caller is the newspaper's lead photo for a pre- save's
// subject_name (the rolled pool's candidate; the sim no longer writes it).
std::uint32_t name_seed(const std::string& n);

}  // namespace goc::game::ui::book
