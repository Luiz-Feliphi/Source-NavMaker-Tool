/* The checksum both sides compute over the loaded fields: FNV-1a (64 bit) over 32-bit words, little endian.
 * Stream order: version, sub-version, analyzed, places (length and bytes of each name), has-unnamed, area count,
 * then per area in file order: id, attribute word, nw, se, ne_z, sw_z (float bit patterns), the four connection lists
 * (count, ids), hiding spots (count; id, x, y, z, flags), encounters (count; from, fromDir, to, toDir, spot count;
 * spot id, t as float), place name, ladders up and down (count, ids), occupy times, light, visible set
 * (count; id, attributes), inherited-from id, game data (CS:S approach block bytes); then ladder count and per ladder
 * id, width, top, bottom, length, dir, five area ids. What the engine drops while loading (self connections,
 * repeated ladder ids, unknown visible areas) is already applied. */
#ifndef NAV_HASH_H
#define NAV_HASH_H
#include <stdint.h>
typedef struct { uint64_t h; } nav_hash;
static inline void nav_hash_init(nav_hash *s) { s->h = 1469598103934665603ull; }
static inline void nav_hash_u32(nav_hash *s, uint32_t v)
{ for (int i = 0; i < 4; i++) { s->h ^= (uint8_t)(v >> (8 * i)); s->h *= 1099511628211ull; } }
static inline void nav_hash_f32(nav_hash *s, float f) { union { float f; uint32_t u; } c; c.f = f; nav_hash_u32(s, c.u); }
#endif
