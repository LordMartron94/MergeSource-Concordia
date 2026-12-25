#include <nexus.h>

#include "./c_internal.h"

#define C_VERSION_PARTS    3U
#define C_VERSION_PART_MAX 65535U
#define C_RANGE_ANY        "*"

/* Summary: reads "major.minor.patch" at *at and moves *at past it. */
static boolean c_version_scan(const char *text, uint_large *at, NexusSemanticVersion *out_version) {
  uint32     parts[C_VERSION_PARTS];
  uint32     part;
  uint32     value;
  uint_large next = *at;
  uint_large first;

  for (part = 0U; part < C_VERSION_PARTS; part++) {
    value = 0U;
    first = next;

    for (;;) {
      if (text[next] < '0' || text[next] > '9' || value > C_VERSION_PART_MAX) {
        break;
      }

      value = (value * 10U) + (uint32)(text[next] - '0');
      next++;
    }

    if (next == first || value > C_VERSION_PART_MAX || (text[first] == '0' && next - first > 1U)) {
      return FALSE;
    }

    parts[part] = value;

    if (part + 1U < C_VERSION_PARTS) {
      if (text[next] != '.') {
        return FALSE;
      }

      next++;
    }
  }

  *at          = next;
  *out_version = nexus_version_pack(0U, (uint16)parts[0], (uint16)parts[1], (uint16)parts[2]);

  return TRUE;
}

boolean c_version_parse(const char *text, NexusSemanticVersion *out_version) {
  NexusSemanticVersion version;
  uint_large           at = 0U;

  if (!c_version_scan(text, &at, &version) || text[at] != '\0') {
    return FALSE;
  }

  *out_version = version;

  return TRUE;
}

boolean c_version_range_parse(const char *text, NexusSemanticVersion version, boolean *out_holds) {
  NexusSemanticVersion bound;
  uint_large           at    = 0U;
  boolean              holds = TRUE;

  boolean accepts_below;
  boolean accepts_equal;
  boolean accepts_above;

  uint16 variant;
  uint16 major;
  uint16 bound_major;
  uint16 minor;
  uint16 patch;

  if (nexus_strings_string_equals(text, C_RANGE_ANY)) {
    *out_holds = TRUE;

    return TRUE;
  }

  if (text[0] == '^') {
    at = 1U;

    if (!c_version_scan(text, &at, &bound) || text[at] != '\0') {
      return FALSE;
    }

    nexus_version_unpack(version, &variant, &major, &minor, &patch);
    nexus_version_unpack(bound, &variant, &bound_major, &minor, &patch);
    *out_holds = version >= bound && major == bound_major;

    return TRUE;
  }

  for (;;) {
    accepts_below = text[at] == '<';
    accepts_above = text[at] == '>';
    accepts_equal = text[at] == '=';

    if (!accepts_below && !accepts_above && !accepts_equal) {
      return FALSE;
    }

    at++;

    if (!accepts_equal && text[at] == '=') {
      accepts_equal = TRUE;
      at++;
    }

    if (!c_version_scan(text, &at, &bound)) {
      return FALSE;
    }

    if (version < bound) {
      holds = holds && accepts_below;
    } else if (version > bound) {
      holds = holds && accepts_above;
    } else {
      holds = holds && accepts_equal;
    }

    if (text[at] == '\0') {
      break;
    }

    if (text[at] != ' ') {
      return FALSE;
    }

    for (;;) {
      if (text[at] != ' ') {
        break;
      }

      at++;
    }
  }

  *out_holds = holds;

  return TRUE;
}

NexusSemanticVersion c_version_verified_parse(const char *text) {
  NexusSemanticVersion version = 0U;

  if (!c_version_parse(text, &version)) {
    NEXUS_PROGRAM_PANIC("the version \"%s\" of a verified manifest does not parse", text);
  }

  return version;
}

boolean c_version_range_holds(const char *range, NexusSemanticVersion version) {
  boolean holds = TRUE;

  if (range != NULL && !c_version_range_parse(range, version, &holds)) {
    NEXUS_PROGRAM_PANIC("the version range \"%s\" of a verified manifest does not parse", range);
  }

  return holds;
}
