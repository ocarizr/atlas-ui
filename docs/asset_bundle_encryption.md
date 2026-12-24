# Authenticated bundle encryption

Atlas protects packaged asset bytes against casual offline inspection and
detects modifications before publishing an asset read. A client authorized to
decrypt assets can inspect its process memory or capture decoded assets. Asset
IDs, types, dependencies, sizes, layout and key IDs are visible in the manifest.
Encryption does not provide replay protection against an older valid package.

Projects opt in and choose AES-256-GCM, AES-128-GCM or ChaCha20-Poly1305.
A project has a default key ID, with optional overrides per asset type.
The default authenticates the index and protects payloads without overrides.
A key ID identifies an immutable version of a project-specific, random
32-byte secret. Rotation assigns a fresh ID and secret. Retain old versions
only while clients still need to read their packages.

The OpenSSL 3 EVP adapter implements authenticated encryption. OpenSSL HKDF
with SHA-256 derives a package-local key per suite and key ID from a fresh
256-bit random package salt. A 96-bit nonce encodes a unique counter within
each derived key. Counter zero authenticates the manifest. Chunk counters start
at one in canonical manifest order. Packaging the same inputs may produce
different ciphertext. Verification compares authenticated logical content.
No plaintext fallback is allowed when the mount policy requires encryption.

A host supplies project credentials explicitly. Keep key bytes in an OS
credential vault, CI secret store or authorized delivery service. Project
settings and the bundle carry only non-secret identifiers. Shipping every
fragment needed to reconstruct a key gives the recipient access to it and
offers obfuscation only. Keep native C++ executable protection separate from
asset encryption. For release distribution, keep private symbol files off
the client. Exported ABI names and literal text required at runtime may still
be observable.

## C++ consumer migration

The `atlas::asset_crypto` API now returns `cipher_result<T>`, an
`atlas::result<T, cipher_error>`. Rebuild consumers and load the installed
`result.cmake` export before `asset_crypto.cmake`. The static library still
requires `OpenSSL::Crypto`. Exception settings remain private to the producer.
Existing package bytes and policy spellings are unchanged.

- Check `parse_suite`, `suite_name` and `fresh_salt` before using their values.
  The plaintext policy `none` is valid in settings. It cannot create a cipher.
- Replace direct construction with `bundle_cipher::create(algorithm, key, salt, id)`.
  On success, move the unique owner out of `*result.value_if()` or borrow the
  cipher while the result lives. Cache only successful derivations.
- Check `seal` before appending its tag. Discard the private output on failure.
  Check `open` before decoding or publishing any bytes. Every failed open
  erases the supplied payload, including failures before authentication.
  Use `error_if()` to inspect the error while the result lives.

The writer, settings loader and manifest loader still report rejected
inputs through their existing validation APIs. The streaming read path
reports rejected payloads as `read_errc::invalid_data` and releases its
reservations without delivering asset bytes.

## Configure and use a package

1. In the editor's Project tab, open **Project Settings**. Choose the suite
   and a positive default key version. Optionally assign different versions
   to asset types, one entry per line, such as `audio=2`. AES-256-GCM is a
   general-purpose choice. Use a cryptographically random 32-byte credential
   for each version and enter it as 64 hexadecimal digits.
2. Use **Store key** to provision the selected version for the current user
   in Windows Credential Manager. **Save** writes the public policy to
   `bundle-encryption.yaml`. Keeping old versions in the vault lets the
   runtime open packages built before rotation.
3. Cook the project normally, then package with the optional encryption
   policy. Omit `--encrypt-project` for a plaintext package. Use a new output
   directory for each encrypted build because generations are immutable and
   encryption uses fresh randomness.

```text
atlas_package --input cooked --output dist --profile zstd --encrypt-project atlas.project.yaml
atlas_game --bundle dist/manifest.atlas --startup-ui <asset-id> --encrypted-project <namespace>
```

A process host such as CI may inject the same key in
`ATLAS_BUNDLE_KEY_<namespace>_<version>`, using the 32-digit catalog namespace
and the decimal credential version. Do not supply key bytes in command-line
arguments. On Windows, a supplied environment credential takes precedence
over a local vault entry. The runtime's explicit `--encrypted-project`
selection pins the expected namespace and requires authenticated encryption.
