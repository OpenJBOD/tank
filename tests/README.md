# Tests

Unit and route-level tests for Tank, built with Zephyr's ztest and run on the host with `native_sim`. No board is needed.

## Running

From the Zephyr workspace created in the main README, with the venv active:

```bash
west twister -T tank/tests -p native_sim/native/64 --inline-logs
```

Use `native_sim/native/64` on ARM64 hosts (and any 64-bit host). The 32-bit `native_sim` board also works on x86_64 Linux with a multilib toolchain installed (`gcc-multilib` on Debian and Ubuntu). Every suite is allowed on both boards, and CI runs both.

To run a single suite:

```bash
west twister -T tank/tests/parse_util -p native_sim/native/64 --inline-logs
```

Each suite is a directory with its own `CMakeLists.txt`, `prj.conf` and `testcase.yaml`, and compiles only the Tank sources it exercises.

## CI

`.github/workflows/test.yml` runs the suite on pull requests and on pushes to `main`.
