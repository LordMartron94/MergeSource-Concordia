#include <nexus.h>
#include <echo.h>
#include <proteus.h>

#include "../concordia.h"

/*
Summary: concordia_seal seals and signs a package directory.

  concordia_seal <package directory> <raw seed file>
  concordia_seal --public-key <raw seed file>

The seed file holds the 32 bytes of an Ed25519 seed, as proteus_sign reads it,
and only its owner may have access to it.
*/

#define C_SEAL_USAGE             "Usage: concordia_seal <package directory> <raw-seed-file>\n       concordia_seal --public-key <raw-seed-file>\n"
#define C_SEAL_PRINT_LINE        "%s\n"
#define C_SEAL_SEALED            "Sealed %s.\nPublic key: %s\n"
#define C_SEAL_OPTION_PUBLIC_KEY "--public-key"
#define C_SEAL_ERROR_CAPACITY    2048U

static void c_seal_error_print(NexusError *error) {
  char buffer[C_SEAL_ERROR_CAPACITY];

  (void)!nexus_program_errors_error_print(error, buffer, NEXUS_SIZEOF(buffer));
  buffer[NEXUS_SIZEOF(buffer) - 1U] = '\0';

  /* With standard error gone there is nowhere left to say anything. */
  NEXUS_PROGRAM_CHECK(nexus_stdio_stderr_write_formatted(C_SEAL_PRINT_LINE, buffer));
  NEXUS_PROGRAM_CHECK(nexus_stdio_stderr_flush());
}

/* Summary: seals with a Proteus runtime, which reads what a binary declares. */
static NexusError *c_seal_package_seal(const NexusPath *directory, const byte private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE]) {
  EchoRuntime    *echo = NULL;
  ProteusRuntime *proteus;
  NexusError     *error;
  NexusError     *close_error;

  error = echo_runtime_create(NULL, &echo);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = echo_runtime_start(echo);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    proteus = proteus_runtime_create(echo, NULL);
    error   = concordia_package_seal(proteus, directory, private_key);
    proteus_runtime_destroy(proteus);

    close_error = echo_runtime_close(echo);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = close_error;
    }
  }

  echo_runtime_destroy(echo);

  return error;
}

int main(int argc, char **argv) {
  NexusPath   key_path;
  NexusPath   directory;
  NexusError *error;
  byte        private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE];
  byte        public_key[NEXUS_SIGNATURE_ED25519_PUBLIC_KEY_SIZE];
  char        public_text[NEXUS_HASH_HEX_BUFFER_SIZE(NEXUS_SIGNATURE_ED25519_PUBLIC_KEY_SIZE)];
  boolean     is_public_only;

  if (argc != 3 || nexus_strings_string_length_get(argv[1]) > NEXUS_FILESYSTEM_MAX_PATH_LENGTH ||
      nexus_strings_string_length_get(argv[2]) > NEXUS_FILESYSTEM_MAX_PATH_LENGTH) {
    NEXUS_PROGRAM_CHECK(nexus_stdio_stderr_write_cstring(C_SEAL_USAGE));

    return 1;
  }

  is_public_only = nexus_strings_string_equals(argv[1], C_SEAL_OPTION_PUBLIC_KEY);
  key_path       = nexus_filesystem_path_create(argv[2]);
  error          = nexus_filesystem_bytes_read_private(&key_path, private_key, NEXUS_SIZEOF(private_key));

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_signature_ed25519_public_key_get(private_key, public_key);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !is_public_only) {
    directory = nexus_filesystem_path_create(argv[1]);
    error     = c_seal_package_seal(&directory, private_key);
  }

  nexus_memory_bytes_clear_secure(private_key, NEXUS_SIZEOF(private_key));

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    nexus_hash_digest_format(public_key, NEXUS_SIZEOF(public_key), public_text, NEXUS_SIZEOF(public_text));

    if (is_public_only) {
      error = nexus_stdio_stdout_write_formatted(C_SEAL_PRINT_LINE, public_text);
    } else {
      error = nexus_stdio_stdout_write_formatted(C_SEAL_SEALED, argv[1], public_text);
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_stdio_stdout_flush();
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    c_seal_error_print(error);

    return 1;
  }

  return 0;
}
