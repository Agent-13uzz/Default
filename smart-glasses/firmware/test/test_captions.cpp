// Host-side tests for captions.h. Run:
//   g++ -std=c++11 -Wall -Wextra -I../caption_glasses test_captions.cpp -o /tmp/t && /tmp/t
#include <stdio.h>
#include <string.h>
#include "captions.h"

static int failures = 0;
#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); failures++; } \
  } while (0)

static char out[CAP_MAX_LINES][CAP_MAX_COLS + 1];

int main() {
  // Short text fits on one line.
  CHECK(capLayoutTail("hello world", 21, 6, out) == 1);
  CHECK(strcmp(out[0], "hello world") == 0);

  // Wraps at spaces.
  CHECK(capLayoutTail("the quick brown fox jumps", 10, 6, out) == 3);
  CHECK(strcmp(out[0], "the quick") == 0);
  CHECK(strcmp(out[1], "brown fox") == 0);
  CHECK(strcmp(out[2], "jumps") == 0);

  // A space exactly at the column limit still breaks cleanly.
  CHECK(capLayoutTail("abcde fghij", 5, 6, out) == 2);
  CHECK(strcmp(out[0], "abcde") == 0);
  CHECK(strcmp(out[1], "fghij") == 0);

  // Over-long words are split.
  CHECK(capLayoutTail("abcdefghijkl", 5, 6, out) == 3);
  CHECK(strcmp(out[0], "abcde") == 0);
  CHECK(strcmp(out[2], "kl") == 0);

  // Only the last lines are kept, oldest first.
  CHECK(capLayoutTail("one two three four five", 5, 2, out) == 2);
  CHECK(strcmp(out[0], "four") == 0);
  CHECK(strcmp(out[1], "five") == 0);

  // Empty and whitespace-only input.
  CHECK(capLayoutTail("", 21, 6, out) == 0);
  CHECK(capLayoutTail("    ", 21, 6, out) == 0);

  // Sanitising: UTF-8 bytes become '?', newlines become spaces.
  char clean[32];
  capSanitize(clean, "caf\xc3\xa9\nok", sizeof(clean));
  CHECK(strcmp(clean, "caf?? ok") == 0);

  // Partial then commit.
  CaptionState s;
  s.clear();
  s.setPartial("hello wor");
  CHECK(s.layout(21, 6, out) == 1 && strcmp(out[0], "hello wor") == 0);
  s.commit("hello world");
  CHECK(s.partial[0] == '\0');
  s.setPartial("how are");
  CHECK(s.layout(21, 6, out) == 1 && strcmp(out[0], "hello world how are") == 0);

  // History drops the oldest whole words when full, never overflows.
  s.clear();
  char sentence[64];
  for (int i = 0; i < 200; i++) {
    snprintf(sentence, sizeof(sentence), "sentence number %d is here", i);
    s.commit(sentence);
    CHECK(strlen(s.history) < CAP_HISTORY);
  }
  CHECK(strstr(s.history, "sentence number 199 is here") != NULL);
  CHECK(strstr(s.history, "sentence number 0 ") == NULL);
  CHECK(s.history[0] != ' ');
  int n = s.layout(21, 6, out);
  CHECK(n == 6);
  CHECK(strcmp(out[4], "is here sentence") == 0);
  CHECK(strcmp(out[5], "number 199 is here") == 0);

  // A single commit longer than the partial buffer is truncated safely.
  char huge[1000];
  memset(huge, 'x', sizeof(huge) - 1);
  huge[sizeof(huge) - 1] = '\0';
  s.clear();
  s.commit(huge);
  CHECK(strlen(s.history) == CAP_PARTIAL - 1);

  if (failures) { printf("%d failure(s)\n", failures); return 1; }
  printf("All caption tests passed\n");
  return 0;
}
