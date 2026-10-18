# Architecture and contracts

## Boundaries

The broker (LocalSystem) alone opens the database, validates identity, compares normalized face templates and releases credentials. The vision process receives camera/model settings and returns embeddings, quality/liveness status and optional in-memory preview frames. It never receives stored credentials or account templates. The provider never loads ONNX Runtime or opens the database. The console is a non-elevated WebView2 shell; device settings require a separate elevated window.

Vision uses a restricted token with privileges disabled, Users/Everyone and a random per-worker SID as restricting SIDs, and a one-process, kill-on-close job. Windows therefore performs an additional ACL check: public model/program files are readable, while the broker's private database and authentication pipe grant none of those SIDs access. A private noninteractive window station/desktop and worker default object DACL grant only SYSTEM and the random SID, allowing native libraries to initialize without granting other users access to worker threads. The broker's existing desktop ACL is not changed. Diagnostics verifies ERROR_ACCESS_DENIED on the DB, model readability, session initialization and a synthetic blank-image detector inference. Startup configuration uses only the inherited private handle. This is not an AppContainer or a defense against a compromised kernel/administrator. A single camera lease prevents parallel enrollment/authentication. Worker lifetime is bounded by broker pipe timeouts and service shutdown cancellation.

## Public interfaces

The 32-byte little-endian envelope consists of magic `FLG3` (4), version (2), message type (2), payload length (4), request ID (8), attempt ID (8), session ID (4). Maximum payload is 1 MiB. Public endpoints use JSON payloads; private worker frame results use CBOR to avoid JSON expansion for JPEG bytes. Each public request yields a response with the same correlation fields. Authentication streams Progress/ack pairs before its sole AuthenticationResult; successful submission is followed by SubmissionResult.

`FaceLogin3.Auth` accepts only SYSTEM. `FaceLogin3.Management` permits interactive users and administrators, authenticates each caller's token and scopes account operations to that token's SID. Neither a caller-supplied SID nor the email is authorization. Both reject remote clients; clients require a SYSTEM server. Pipe handles use overlapped I/O and bounded cancellation. SYSTEM and administrators are trusted machine principals; pipe path/PID alone is not account authorization.

The management endpoint has no credential-read operation. A capture produces a random one-use enrollment nonce bound to SID and model compatibility with a two-minute expiry. Commit requires a new native password prompt and Windows password validation returning the same SID. DPAPI ciphertext, never plaintext passwords, is carried by JSON. Password storage requires explicit passwordless state; failed decryption cannot become an empty password.

## Account and credential rules

The SID is the stable key. UPN is metadata. MSA requires a MicrosoftAccount authority or a verified MicrosoftAccount shadow SID. AD uses the resolved domain/SAM name. A cached identity is eligible only when it was previously verified, belongs to the same SID and includes a usable authority and username. Inability to resolve identity otherwise stops submission. Entra remains an explicit unsupported type.

Native packing uses KERB_INTERACTIVE_UNLOCK_LOGON with buffer-relative UNICODE_STRING offsets and the appropriate message type. Negotiate IDs are queried per machine and never hardcoded. Passwords are protected for both logon and unlock. A move-only Secret owns transient plaintext; decoded credential transport and packed results are wiped on destruction. Windows rejects remain terminal for the attempt and require fresh user input.

## Data and models

SQLite transactions protect account/password/template insertion and deletion. DPAPI protects the account identity blob, password blob and embeddings. File ACLs restrict database, journal, worker configuration, model and log paths. Templates retain recognizer weights hash, model ID, alignment and preprocessing versions. Switching models leaves old templates visible but excludes them from matching. No automatic fallback or old-template conversion is permitted.

The matching stage computes cosine similarity after validating finite 512-D vectors. It compares best scores per account, enforces a runner-up margin and requires consecutive matching frames. Unlock is bound to the existing session SID; initial logon may search enrolled accounts. No multi-person frame can yield an embedding. Missing optional liveness models are explicit failures when that mode is selected.

## Deployment

CLSID `{CA82F593-3B1A-4F3E-B5E0-626A30300001}`, service `FaceLoginBroker3`, pipes and `%ProgramData%\FaceLogin3` are independent from v2. Deployment only accepts a direct child of Windows' known Program Files directory and seals its ACL before registering a SYSTEM service; writable workspace/custom paths are rejected. Import validates model hashes before staging and renaming. `enable` checks service/model health, preserves the old provider registry subtree and service state, stops the old service and registers v3. `recover` unregisters v3 without loading its DLL, stops the broker, and restores the prior provider/service. Installer cleanup uses its generated file list rather than recursively deleting the installation directory. Data purge is deliberately an explicit manual operation in the development installer.

Automatic initial sign-in uses a SYSTEM-only claim, issued once per session entry and reset on logoff. Provider re-enumeration cannot consume another automatic attempt. Ordinary locked-session recognition is explicitly submitted. Session lock/logoff/disconnect invalidates in-flight captures and enrollment nonces through a service epoch. This behavior still requires LogonUI real-machine acceptance.
