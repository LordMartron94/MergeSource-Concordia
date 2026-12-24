#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_VERSION_PARTS    3U
#define C_VERSION_PART_MAX 65535U

boolean c_version_parse(const char *text, NexusSemanticVersion *out_version) {
  uint32     parts[C_VERSION_PARTS];
  uint32     part;
  uint32     value;
  uint_large at = 0U;
  uint_large first;

  for (part = 0U; part < C_VERSION_PARTS; part++) {
    value = 0U;
    first = at;

    for (;;) {
      if (text[at] < '0' || text[at] > '9' || value > C_VERSION_PART_MAX) {
        break;
      }

      value = value * 10U + (uint32)(text[at] - '0');
      at++;
    }

    if (at == first || value > C_VERSION_PART_MAX || (text[first] == '0' && at - first > 1U)) {
      return FALSE;
    }

    if (text[at] != (part + 1U < C_VERSION_PARTS ? '.' : '\0')) {
      return FALSE;
    }

    parts[part] = value;
    at++;
  }

  *out_version = nexus_version_pack(0U, (uint16)parts[0], (uint16)parts[1], (uint16)parts[2]);

  return TRUE;
}
