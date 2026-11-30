<!-- SPDX-License-Identifier: Apache-2.0 -->

# Integration — nexora-adapt

```cmake
add_subdirectory(path/to/nexora-adapt)
target_link_libraries(my_app PRIVATE nexora::adapt)
```

The build target is `nexora::adapt`. There is no mandatory sibling dependency. Tests, examples, benchmarks, and research are opt-in. Installed package name is `nexora-adapt`. Manual integration compiles production source file(s) with the public include directory; header-only use is not promised.
