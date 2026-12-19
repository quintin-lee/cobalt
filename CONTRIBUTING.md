# Contributing to Cobalt

Thank you for your interest in contributing to Cobalt!

## Development Workflow

1. Fork the repository
2. Create a feature branch (`git checkout -b feat/your-feature`)
3. Make your changes
4. Run tests (`cd build && ctest`)
5. Commit with [gitmoji](https://gitmoji.dev/) format
6. Push and create PR

## Commit Format

```
[type](scope): [emoji] subject
```

### Types
- `feat` ✨ - New feature
- `fix` 🐛 - Bug fix
- `docs` 📝 - Documentation
- `refactor` ♻️ - Code restructuring
- `test` ✅ - Tests
- `chore` 🧹 - Maintenance

## Code Style

- C11 standard
- 4-space indentation
- K&R brace style
- snake_case for functions/variables
- Include guards on all headers

## Verification Helper

Use `scripts/verify.sh` for a low-noise local gate (full logs under `.verify-logs/`):

```bash
./scripts/verify.sh -q check           # lines + format + build + unit tests + ABI check
./scripts/verify.sh -q build unit      # build and run unit tests only
./scripts/verify.sh -q format lines tidy abi # style, size, static checks and symbol audit
./scripts/verify.sh -q asan            # sanitizer run (also: ubsan, tsan, valgrind)
./scripts/verify.sh -q coverage        # coverage build + threshold check
./scripts/verify.sh -qq check          # completely silent on success
```

On failure the script prints the failing step's log path and last 40 lines (`--tail N` to tune).

### File Size Limit

Every `.c` and `.h` file under `src/`, `include/`, `tests/`, and `examples/` must stay at or below
**800 lines**. Split oversized modules into focused files and shared private headers instead of
growing a monolith. The gate runs in CI and locally via `./scripts/verify.sh -q lines`; override the
threshold temporarily with `COBALT_MAX_FILE_LINES=<n> ./scripts/check_line_limits.sh`.

## Testing

All changes must pass existing tests:
```bash
cd build
ctest --output-on-failure
```

## Architecture

Cobalt follows an 8-layer architecture:
- L8: Platform (OS abstraction)
- L7: Memory & Runtime
- L6: Object System
- L5: Interfaces
- L4: Containers
- L3: Algorithms
- L2: Modules
- L1: Applications

See [RFC/COBALT_L1_OBJECT_BASE_v2.md](docs/RFC/COBALT_L1_OBJECT_BASE_v2.md) for details.
