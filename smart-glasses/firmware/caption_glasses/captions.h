// captions.h - caption history and word-wrap layout for the glasses display.
//
// Plain C/C++ with no Arduino dependencies, so it can be unit-tested on a
// computer (see ../../test/test_captions.cpp).

#pragma once
#include <string.h>

#define CAP_MAX_COLS 32        // widest line supported (characters)
#define CAP_MAX_LINES 8        // most lines supported on screen
#define CAP_HISTORY 600        // committed text kept for scroll-back (bytes)
#define CAP_PARTIAL 256        // longest in-progress text kept (bytes)

// Copies src into dst (capacity cap), keeping printable ASCII only.
// Tabs/newlines become spaces; other bytes (e.g. UTF-8) become '?'.
static inline void capSanitize(char* dst, const char* src, int cap) {
  int n = 0;
  for (; *src && n < cap - 1; src++) {
    unsigned char c = (unsigned char)*src;
    if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    else if (c < 32 || c > 126) c = '?';
    dst[n++] = (char)c;
  }
  dst[n] = '\0';
}

// Word-wraps text into lines of at most maxCols characters, breaking at
// spaces (words longer than a line are split). Writes the LAST maxLines
// lines into out, oldest first, and returns how many were written.
static inline int capLayoutTail(const char* text, int maxCols, int maxLines,
                                char out[][CAP_MAX_COLS + 1]) {
  if (maxCols > CAP_MAX_COLS) maxCols = CAP_MAX_COLS;
  if (maxLines > CAP_MAX_LINES) maxLines = CAP_MAX_LINES;
  if (maxCols < 1 || maxLines < 1) return 0;

  char ring[CAP_MAX_LINES][CAP_MAX_COLS + 1];
  int count = 0;
  const char* p = text;

  while (*p) {
    while (*p == ' ') p++;
    if (!*p) break;

    int remaining = (int)strlen(p);
    int n = remaining;
    if (remaining > maxCols) {
      // Break at the last space within the first maxCols+1 characters.
      n = maxCols;
      for (int i = maxCols; i > 0; i--) {
        if (p[i] == ' ') { n = i; break; }
      }
    }

    int len = n;
    while (len > 0 && p[len - 1] == ' ') len--;
    char* line = ring[count % maxLines];
    memcpy(line, p, len);
    line[len] = '\0';
    count++;
    p += n;
  }

  int shown = count < maxLines ? count : maxLines;
  int first = count - shown;
  for (int i = 0; i < shown; i++) {
    strcpy(out[i], ring[(first + i) % maxLines]);
  }
  return shown;
}

// Committed (final) caption text plus the in-progress (partial) text.
struct CaptionState {
  char history[CAP_HISTORY];
  char partial[CAP_PARTIAL];

  void clear() { history[0] = '\0'; partial[0] = '\0'; }

  void setPartial(const char* text) { capSanitize(partial, text, CAP_PARTIAL); }

  // Appends finished text to the history and clears the partial. When the
  // history is full, the oldest words are dropped.
  void commit(const char* text) {
    char clean[CAP_PARTIAL];
    capSanitize(clean, text, CAP_PARTIAL);
    partial[0] = '\0';
    if (!clean[0]) return;

    int addLen = (int)strlen(clean) + 1;  // plus separating space
    int curLen = (int)strlen(history);
    if (curLen + addLen >= CAP_HISTORY) {
      int drop = curLen + addLen - (CAP_HISTORY - 1);
      while (drop < curLen && history[drop] != ' ') drop++;  // whole words
      if (drop >= curLen) {
        history[0] = '\0';
      } else {
        memmove(history, history + drop + 1, curLen - drop);  // keeps '\0'
      }
      curLen = (int)strlen(history);
    }
    if (curLen > 0) strcat(history, " ");
    strncat(history, clean, CAP_HISTORY - 1 - strlen(history));
  }

  // Lays out history + partial; returns the number of lines written.
  int layout(int maxCols, int maxLines, char out[][CAP_MAX_COLS + 1]) const {
    static char combined[CAP_HISTORY + CAP_PARTIAL + 2];
    strcpy(combined, history);
    if (partial[0]) {
      if (combined[0]) strcat(combined, " ");
      strcat(combined, partial);
    }
    return capLayoutTail(combined, maxCols, maxLines, out);
  }
};
