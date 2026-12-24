#pragma once

#include <nexus.h>

#include "../concordia.h"

#define C_MANIFEST_FILE "concordia.json"

/* A verified package. The public part comes first. */
typedef struct CPackage {
  ConcordiaPackage package;
} CPackage;

/* What verifying one directory found: a package, or why there is none. */
typedef struct CVerification {
  CPackage          *package; /* NULL when the package is refused */
  ConcordiaIssueKind kind;
  const char        *identifier; /* NULL when the manifest gives none */
  const char        *detail;
} CVerification;

/* ---- LIST: a growable array in an arena ---- */

/* Summary: appends a copy of element to the array at *items. */
extern void c_list_append(NexusDataArena *arena, void **items, uint32 *count, uint32 *capacity, const void *element, uint_large element_size);

/* ---- VERSION ---- */

/* Summary: reads "major.minor.patch", each at most 65535 and without a leading zero. */
extern boolean c_version_parse(const char *text, NexusSemanticVersion *out_version);

/* ---- PACKAGE ---- */

/*
Summary: reads and verifies the package in a directory. What is wrong with the
  package is in out_verification; an error is an unreadable directory or I/O.
*/
extern NEXUS_NODISCARD NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust,
                                                    CVerification *out_verification);
