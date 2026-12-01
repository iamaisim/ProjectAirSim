# ProjectAirSim C++ Client Tests

This directory contains tests for the C++ client.

## Test types

| Test | Target | Requires a real Unreal/simserver instance | Purpose |
| --- | --- | --- | --- |
| Mocked unit test | `cpp_client_mocked_unit_tests` | No | Validates the C++ client with a mocked NNG transport (`FakeNNGI`). |
| Integration test | `cpp_client_unit_tests` | Yes | Validates C++ client connectivity to a real Unreal/ProjectAirSim instance. |

The mocked suite checks spawn messages and output parameters for 21 `World`
APIs: received values, omitted outputs, server rejection, malformed responses,
and disconnected transport. Errors must preserve the previous output value.

## Build

From the repository root:

```bash
cmake --build client/cpp/build_linux/Debug --target cpp_client_mocked_unit_tests -j16
cmake --build client/cpp/build_linux/Debug --target cpp_client_unit_tests -j16
```

## Run the mocked test

This test does not require Unreal to be running.

```bash
./client/cpp/build_linux/Debug/cpp_client_mocked_unit_tests
```

Expected output:

```text
[OK] C++ client unit tests passed
```

## Run the test against a real Unreal instance

Start Unreal/ProjectAirSim or the simserver first, then run:

```bash
./client/cpp/build_linux/Debug/cpp_client_unit_tests
```

The test should pass when Unreal is running and the server is listening on
`127.0.0.1`.

If Unreal is not running, the test should fail with the following output:

```text
[FAIL] Client::Connect(127.0.0.1) failed: ...
[INFO] Start Unreal/ProjectAirSim simserver before running this integration test.
```

## Use another host

The integration test accepts the host as its first argument:

```bash
./client/cpp/build_linux/Debug/cpp_client_unit_tests 192.168.0.50
```

## Files

| File | Description |
| --- | --- |
| `CppClientUnitTests.cpp` | Unit tests with a mocked NNG transport. |
| `CppClientIntegrationTests.cpp` | Connectivity test against a real Unreal/ProjectAirSim instance. |
| `FakeNNGI.h` / `FakeNNGI.cpp` | Fake NNG implementation for the unit tests. |

