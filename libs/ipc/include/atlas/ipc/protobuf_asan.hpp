/**
 * @file
 * @brief Match repeated-field annotations to the uninstrumented Protobuf parser.
 */

#pragma once

#include <absl/base/dynamic_annotations.h>

// The vcpkg parser grows packed fields without updating ASan's container bounds.
// Keep ordinary ASan checks and restore Abseil's annotations after RepeatedField.
#pragma push_macro("ABSL_ANNOTATE_CONTIGUOUS_CONTAINER")
#undef ABSL_ANNOTATE_CONTIGUOUS_CONTAINER
/// @brief Match the parser's unannotated container operations.
#define ABSL_ANNOTATE_CONTIGUOUS_CONTAINER(beg, end, old_mid, new_mid) ((void)0)
#include <google/protobuf/repeated_field.h>
#pragma pop_macro("ABSL_ANNOTATE_CONTIGUOUS_CONTAINER")
