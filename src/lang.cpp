// ============================================================
//  lang.cpp  —  GUI string table (see lang.h)
// ============================================================
#include "lang.h"
#include "settings.h"

static const char* const STRINGS[(int)Str::COUNT][LANG_COUNT] = {
#define LANG_ROW(id, en, cz) {en, cz},
  LANG_STRINGS(LANG_ROW)
#undef LANG_ROW
};

const char* tr(Str id) {
  uint8_t l = settings.language < LANG_COUNT ? settings.language : LANG_EN;
  return STRINGS[(int)id][l];
}
