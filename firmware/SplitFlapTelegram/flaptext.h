// Turns a message into flap codes, one byte per flap, and back into readable text.
// The two flap sets differ only in the last 10 spots of the drum.
#pragma once

const char LETTERS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ";   // same on every board, blank sits at the magnet
const int NUM_CHARS = 37;                               // flaps per drum
const int FIRST_EXTRA = 27;                             // drum spot of the first digit or emoji

// What the last 10 flaps of a board are.
enum FlapSet { NUMBERS = 0, EMOJI_SET_1 = 1, EMOJI_SET_2 = 2 };

// Emoji flaps in drum order, one row per set. On the board they are stored as the codes 1-10, which no message can
// contain. Spot 1 is the heart in both sets, so <3 works on either.
struct EmojiFlap { uint32_t cp; const char* utf8; };
const EmojiFlap EMOJI[2][10] = {
  {
    { 0x2764,  "\xE2\x9D\xA4\xEF\xB8\x8F" },   // red heart
    { 0x1F970, "\xF0\x9F\xA5\xB0" },           // smiling face with hearts
    { 0x1F435, "\xF0\x9F\x90\xB5" },           // monkey face
    { 0x1F618, "\xF0\x9F\x98\x98" },           // face blowing a kiss
    { 0x1F63C, "\xF0\x9F\x98\xBC" },           // cat with wry smile
    { 0x1F440, "\xF0\x9F\x91\x80" },           // eyes
    { 0x1F60A, "\xF0\x9F\x98\x8A" },           // smiling face with smiling eyes
    { 0x1F60B, "\xF0\x9F\x98\x8B" },           // face savoring food
    { 0x1F622, "\xF0\x9F\x98\xA2" },           // crying face
    { 0x1FAF0, "\xF0\x9F\xAB\xB0" },           // finger heart
  },
  {
    { 0x2764,  "\xE2\x9D\xA4\xEF\xB8\x8F" },   // red heart
    { 0x1F494, "\xF0\x9F\x92\x94" },           // broken heart
    { 0x1F62D, "\xF0\x9F\x98\xAD" },           // loudly crying face
    { 0x1F622, "\xF0\x9F\x98\xA2" },           // crying face
    { 0x1F60B, "\xF0\x9F\x98\x8B" },           // face savoring food
    { 0x1F914, "\xF0\x9F\xA4\x94" },           // thinking face
    { 0x1F430, "\xF0\x9F\x90\xB0" },           // rabbit face
    { 0x1F440, "\xF0\x9F\x91\x80" },           // eyes
    { 0x1F634, "\xF0\x9F\x98\xB4" },           // sleeping face
    { 0x1F9D1, "\xF0\x9F\xA7\x91" },           // person: the custom flap. Boy and man emojis show it too.
  },
};

// Drum spot of a flap code: 0 = blank, 1-26 = A-Z, 27-36 = digits or emojis. -1 = not on this board.
int flapIndex(char c, int flapSet) {
  if (c == ' ') return 0;
  if (c >= 'A' && c <= 'Z') return c - 'A' + 1;
  if (flapSet == NUMBERS && c >= '0' && c <= '9') return FIRST_EXTRA + (c - '0');
  if (flapSet != NUMBERS && c >= 1 && c <= 10) return FIRST_EXTRA + (c - 1);
  return -1;
}

// An emoji board has no digits, so numbers are spelled out: 7 -> SEVEN, 45 -> FORTY FIVE.
// Three digits or more, or a leading zero, are read one digit at a time: 2026 -> TWO ZERO TWO SIX.
String numberWords(const String& digits) {
  static const char* const ONES[] = { "ZERO", "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX", "SEVEN", "EIGHT", "NINE",
                                      "TEN", "ELEVEN", "TWELVE", "THIRTEEN", "FOURTEEN", "FIFTEEN", "SIXTEEN",
                                      "SEVENTEEN", "EIGHTEEN", "NINETEEN" };
  static const char* const TENS[] = { "", "", "TWENTY", "THIRTY", "FORTY", "FIFTY", "SIXTY", "SEVENTY", "EIGHTY", "NINETY" };
  if (digits.length() == 2 && digits[0] != '0') {
    int n = (digits[0] - '0') * 10 + (digits[1] - '0');
    if (n < 20) return ONES[n];
    String s = TENS[n / 10];
    if (n % 10) { s += ' '; s += ONES[n % 10]; }
    return s;
  }
  String s;
  for (unsigned i = 0; i < digits.length(); i++) { if (i) s += ' '; s += ONES[digits[i] - '0']; }
  return s;
}

// Reads one UTF-8 character starting at i and moves i past it. Broken bytes come back as 0xFFFD.
uint32_t nextCodepoint(const String& s, unsigned& i) {
  uint8_t b = s[i++];
  if (b < 0x80) return b;
  int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
  if (!more) return 0xFFFD;
  uint32_t cp = b & (0x3F >> more);
  while (more--) {
    if (i >= s.length() || ((uint8_t)s[i] & 0xC0) != 0x80) return 0xFFFD;
    cp = (cp << 6) | ((uint8_t)s[i++] & 0x3F);
  }
  return cp;
}

// Message -> flap codes. Anything without a flap on this board becomes a blank.
String normalize(const String& in, int flapSet) {
  String out;
  unsigned i = 0;
  while (i < in.length()) {
    if (in[i] == '<' && i + 1 < in.length() && in[i + 1] == '3') { out += flapSet != NUMBERS ? (char)1 : ' '; i += 2; continue; }
    if (flapSet != NUMBERS && in[i] >= '0' && in[i] <= '9') {
      String digits;
      while (i < in.length() && in[i] >= '0' && in[i] <= '9') digits += in[i++];
      if (out.length() && out[out.length() - 1] != ' ') out += ' ';
      out += numberWords(digits);
      if (i < in.length()) out += ' ';
      continue;
    }
    uint32_t cp = nextCodepoint(in, i);
    if (cp == 0xFE0E || cp == 0xFE0F || (cp >= 0x1F3FB && cp <= 0x1F3FF)) continue;   // text/emoji style, skin tone
    if (cp == 0x200D) { if (i < in.length()) nextCodepoint(in, i); continue; }        // joined emoji: keep the first part
    char c = ' ';
    if (cp < 0x80) {
      c = toupper((int)cp);
      if (c < ' ' || flapIndex(c, flapSet) < 0) c = ' ';                           // control bytes are not flap codes
    } else if (flapSet != NUMBERS) {
      if (cp == 0x1F466 || cp == 0x1F468) cp = 0x1F9D1;                                // boy, man -> person
      for (int k = 0; k < 10; k++) if (EMOJI[flapSet - 1][k].cp == cp) c = k + 1;
    }
    out += c;
  }
  return out;
}

// Flap codes -> UTF-8, for Telegram replies and the settings page.
String readable(const String& codes, int flapSet) {
  String s;
  for (unsigned i = 0; i < codes.length(); i++) {
    char c = codes[i];
    if (flapSet != NUMBERS && c >= 1 && c <= 10) s += EMOJI[flapSet - 1][c - 1].utf8; else s += c;
  }
  return s;
}
