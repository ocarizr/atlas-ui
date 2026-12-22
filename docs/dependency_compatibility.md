# Dependency compatibility and error handling

The [manifest](../vcpkg.json), [overlays](../dependencies/vcpkg-ports/README.md)
and [vendor groups](../.ci/dependencies.yaml) define the build inputs. The
matrix covers Windows x64, C++20, the dynamic MSVC runtime and matching
Debug or Release libraries. Atlas compiles its own code with RTTI disabled.
Existing exception-aware adapters still require stack unwinding. Generated
protocols and imported libraries retain their own compiler settings.

## Checks by boundary

Each row names an integration check in both configurations. A compatibility
smoke checks the installed headers, link inputs and basic runtime behavior.
It cannot establish failure containment in a future application adapter.

| Dependency | Atlas boundary and failure behavior | Evidence and remaining work |
| --- | --- | --- |
| mimalloc or system allocator | [PMR adapter](../libs/memory/src/memory_resource.cpp) uses aligned allocation or the standard new/delete resource. Allocation failure must throw. Use a [bounded reservation](../libs/memory/include/atlas/memory/reservation.hpp) for recoverable capacity limits. | `memory` covers invalid sizes, alignment, zero bytes and live balances. `memory-integration` exercises rollback and reporting. ASan selects the system backend. A refused reservation does not simulate process-wide heap failure. |
| spdlog and fmt | [Structured logging](../libs/diagnostics/src/logging.cpp) creates categories, formats and queues records. [Output](../libs/diagnostics/src/log_output.cpp) counts destination failures. Admission does not guarantee delivery. | `diagnostics` exercises throwing outputs, reentry, overflow, flush and shutdown. Preserve the original error separately. Use [emergency reporting](../libs/diagnostics/include/atlas/diagnostics/emergency.hpp) during exhaustion. Ordinary logging and trace export can allocate. |
| yaml-cpp | Parsing, node access and conversion can throw. Keep the exception boundary around the entire operation, including conversion after parsing. | See [YAML entry points](#yaml-entry-points). Before removing unwinding, translate failures inside the adapter while it still owns the nodes. |
| pugixml | XML load returns a parse status. Atlas schema validation, copying and index construction can still throw. | `asset-catalog` rejects malformed XML. `localization` preserves the published catalog on rejection. Only [read-only validation](localization.md#read-only-validation) accepts an existing definition without XML parsing. |
| EnTT | The [UI tree](../libs/ui/src/tree_state.hpp) owns the registry. Atlas checks handles and lifetimes. Registry and component storage can grow. | `compatibility-dependencies` creates and queries an entity. `ui` rejects removed accessibility targets. Check capacity and rollback before making registry mutation nonthrowing. |
| Lua with the C++ feature | The [VM adapter](../libs/scripting/src/lua_runtime.cpp) contains Lua unwinding at `lua_pcall`. The [service adapter](../libs/scripting/src/domain_bindings.cpp) converts project exceptions into typed rejections before returning to Lua. | Exercise allocation refusal, hooks, debugger interception, failed reload, message delivery and sibling isolation in the [checked APIs](../libs/scripting/README.md#checked-execution). Preserve the [C++ port](../dependencies/vcpkg-ports/lua/README.md) for development, LuaUnit and shipping. The private callback frames still require EH. |
| Protobuf and gRPC | [Generated code](../libs/ipc/CMakeLists.txt) links the matching runtime. Parse status covers malformed bytes. Message storage, channel construction and callbacks have separate failure paths. | `ipc` round-trips a session and rejects invalid wire data. `compatibility-ipc` creates a stub and drains gRPC without sending an RPC. Transport failures remain outside this smoke. Keep the Protobuf overlay paired with installed headers. |
| GoogleTest | The harness links the installed test runtime. Type printers depend on the frontend and standard library. Tests of legacy exception contracts still require EH. | Discovery and execution of the named suites exercise registration, fixtures and parameters. Follow the [driver-specific RTTI policy](windows_development.md#runtime-type-information). Run exception-free client checks outside the harness. |
| RE2 | [Editor query parsing](../apps/editor/content_query.cpp) checks the compiled pattern status before constructing a predicate. Pattern and predicate storage can allocate. | `editor` runs `content_query_test.InvalidQueriesAndExpensivePatterns`. Preserve failure before predicate publication. |
| Zstandard | [Bundle reads](../libs/streaming/src/bundle_reads.cpp) bound the decode context and check the decoded length before copying. Context allocation can fail separately. | `streaming` rejects corrupt frames and false lengths, cancels during decode and recovers the temporary budget. `asset-bundles` exercises compression. |
| OpenSSL | The bundle adapter owns provider resources and maps operation failure at the library boundary. | `asset-crypto` and `asset-bundles` exercise the existing authenticated bundle contract. Keep provider errors separate from storage and allocation errors. |
| DXC, D3D12MA and Windows SDK | [Shader compilation](../libs/platform/windows/renderer/pass_shaders.cpp) checks invocation and compilation status. [GPU allocation](../libs/platform/windows/renderer/resource_allocation.cpp) checks native results. | `renderer` rejects invalid HLSL before publishing a pipeline and exercises WARP resources. Desktop integration requires the Windows backend. WARP tests do not induce physical GPU exhaustion. |
| dav1d, libwebm and Opus | The media wrappers expose decoder and container libraries. | `compatibility-dependencies` opens and closes dav1d, queries libwebm and checks Opus decoder sizing. Malformed stream recovery needs an actual decoder consumer. |

## YAML entry points

| Reader | Failure boundary | Regression check |
| --- | --- | --- |
| [Project descriptor](../libs/application/src/project_descriptor.cpp) | Atlas requires exactly one document after `YAML::LoadAll`. The adapter checks mapping shape, scalar fields and authorized paths. It translates YAML errors to `std::invalid_argument`. | `project_descriptor_test.RejectsInvalidSchemaAndConflictingOwnership` includes broken syntax and multiple documents and verifies no content directory appeared. |
| [Bundle settings](../libs/application/src/bundle_settings.cpp) | A bounded read precedes `LoadAll`. Scalar conversions and required field lookup occur inside the adapter. Invalid YAML and absent fields produce distinct application diagnostics. | `atlas_content_tools.cli` runs the packager with malformed syntax and a sequence in place of the scalar version. Neither may publish output. The repaired input must package successfully. |
| [Package launch](../apps/common/package_launch.cpp) | The reader bounds input to 8 KiB and calls `LoadAll` and `as<T>()`. YAML exceptions can reach [the game entry point](../apps/common/renderer_host.cpp). It returns failure before mounting content. | The same CLI test runs a relocated game with invalid syntax and a non-scalar boolean, then launches the valid package. Configure game and tools together with Windows integration for this branch. |
| [Diagnostics settings](../libs/diagnostics/src/settings.cpp) | The adapter translates YAML errors before creating any backends. | `invalid_settings_tests` rejects invalid keys, types and limits. |

## Reproduce and interpret the checks

Start from the [Windows development environment](windows_development.md) with
the pinned dependencies. Build the complete graph so the CLI can exercise
the relocated game. Keep vendor smokes separate from Atlas behavior.

```powershell
cmake --preset windows-clang
foreach ($mode in 'Debug', 'Release') {
    cmake --build build/windows-clang --config $mode
    ctest --test-dir build/windows-clang -C $mode -L '^compatibility-' --no-tests=error --output-on-failure
    ctest --test-dir build/windows-clang -C $mode -LE '^compatibility-' --no-tests=error --output-on-failure
}
```

For an exception-free **syntax check**, compile separate translation units
with MSVC and clang-cl using `/Zs /std:c++20 /utf-8 /MD /W4 /WX /GR- /EHs-c-`
and `/D_HAS_EXCEPTIONS=0` only in the isolated probes. Omit inherited
`/EHsc`. Require absent `_CPPUNWIND` and `_CPPRTTI` and false Clang
`cxx_exceptions` and `cxx_rtti` features. Use the same vendor include paths
and import definitions as the corresponding Atlas target.

The pinned headers accepted representative calls for YAML conversion,
spdlog and fmt formatting, EnTT entity lifetime, GoogleTest registration,
generated session parsing and gRPC headers, Lua protected calls, pugixml,
RE2, mimalloc, Zstandard and the media headers. MSVC requires `/utf-8`
for the installed fmt configuration. These checks compile without linking.
They do not authorize mixing STL exception modes across a binary interface.
In particular, do not redefine vendor exception macros in one consumer,
substitute a C Lua library, or infer safe unwinding from a successful compile.
Rebuild matched libraries and exercise the failure cases above before
changing a production boundary.
