#include <nexus.h>
#include <proteus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_SIGNED     "it is not signed"
#define C_FAULT_SIGNATURE_SIZE "concordia.sig is not a 64-byte signature"
#define C_FAULT_SIGNER_OUTSIDE "its signer is not trusted for \""
#define C_FAULT_NO_KEY         "no trusted key verifies its signature"
#define C_QUOTE                "\""

#define C_NAMESPACE_SUFFIX ".*"

/*
Summary: TRUE when a signer's identifiers cover identifier, as Proteus matches a
  trusted signer's: exactly, or as a namespace ending in ".*" that needs at
  least one more character after its dot.
*/
static boolean c_trust_identifiers_cover(const char *identifiers, const char *identifier) {
  uint_large length = nexus_strings_string_length_get(identifiers);
  uint_large i;

  if (nexus_strings_string_equals(identifiers, identifier)) {
    return TRUE;
  }

  if (!nexus_strings_string_ends_with(identifiers, C_NAMESPACE_SUFFIX)) {
    return FALSE;
  }

  for (i = 0U; i + 1U < length; i++) {
    if (identifier[i] != identifiers[i]) {
      return FALSE;
    }
  }

  return identifier[length - 1U] != '\0';
}

NexusError *c_trust_signature_check(NexusDataArena *arena, const ConcordiaTrust *trust, const char *identifier, const byte *manifest,
                                    uint_large manifest_size, const byte *signature, uint_large signature_size, const char **out_fault) {
  NexusError *error;
  boolean     is_valid;
  boolean     is_known = FALSE;
  uint32      i;

  *out_fault = NULL;

  if (signature == NULL) {
    if (!trust->allow_unsigned) {
      *out_fault = C_FAULT_NOT_SIGNED;
    }

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (signature_size != NEXUS_SIGNATURE_ED25519_SIZE) {
    *out_fault = C_FAULT_SIGNATURE_SIZE;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  for (i = 0U; i < trust->signer_count; i++) {
    error = nexus_signature_ed25519_verify(trust->signers[i].public_key, manifest, manifest_size, signature, &is_valid);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    if (is_valid && c_trust_identifiers_cover(trust->signers[i].identifiers, identifier)) {
      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    is_known = is_known || is_valid;
  }

  *out_fault = is_known ? c_text_join(arena, C_FAULT_SIGNER_OUTSIDE, identifier, C_QUOTE) : C_FAULT_NO_KEY;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *concordia_trust_loader_apply(const ConcordiaTrust *trust, PPluginLoader *loader) {
  NexusError *error;
  char        key[NEXUS_HASH_HEX_BUFFER_SIZE(NEXUS_SIGNATURE_ED25519_PUBLIC_KEY_SIZE)];
  uint32      i;

  NEXUS_PROGRAM_PRECONDITION(trust != NULL && loader != NULL, "concordia_trust_loader_apply: NULL argument");
  NEXUS_PROGRAM_PRECONDITION(trust->signer_count == 0U || trust->signers != NULL, "concordia_trust_loader_apply: NULL signers");

  /* The text form returns a key that is no key as an error, where the byte form asserts. */
  for (i = 0U; i < trust->signer_count; i++) {
    nexus_hash_digest_format(trust->signers[i].public_key, NEXUS_SIZEOF(trust->signers[i].public_key), key, NEXUS_SIZEOF(key));
    error = proteus_plugin_loader_trusted_signer_add_from_string(loader, key, trust->signers[i].identifiers);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
