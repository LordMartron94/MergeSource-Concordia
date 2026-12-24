#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

const char *c_text_join(NexusDataArena *arena, const char *before, const char *middle, const char *after) {
  uint_large before_length = nexus_strings_string_length_get(before);
  uint_large middle_length = nexus_strings_string_length_get(middle);
  uint_large after_length  = nexus_strings_string_length_get(after);
  char      *joined;

  joined = (char *)nexus_data_arena_allocate(arena, before_length + middle_length + after_length + 1U);
  nexus_memory_bytes_copy(before, joined, before_length);
  nexus_memory_bytes_copy(middle, joined + before_length, middle_length);
  nexus_memory_bytes_copy(after, joined + before_length + middle_length, after_length);

  return joined;
}
