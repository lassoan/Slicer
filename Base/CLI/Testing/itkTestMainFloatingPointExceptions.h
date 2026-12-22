/*=========================================================================

  Program:   Slicer
  Language:  C++

  Floating point exception trapping in CLI module tests.

=========================================================================*/
#ifndef itkTestMainFloatingPointExceptions_h
#define itkTestMainFloatingPointExceptions_h

// CLI test drivers (itkTestMain.h, itkTestMainExtended.h) enable ITK floating
// point exception trapping (itk::FloatingPointExceptions::Enable(), which
// unmasks FE_INVALID and FE_DIVBYZERO) if
// SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS is defined to a non-zero
// value, so that a CLI module performing an invalid operation or a
// divide-by-zero aborts loudly instead of silently producing NaN/inf.
//
// By default, trapping is only enabled when building with GCC, because it is
// the only supported compiler that preserves floating point exception behavior
// by default (-ftrapping-math). Clang (-ffp-exception-behavior=ignore) and MSVC
// (/fp:precise without /fp:except) assume that floating point exceptions are
// never trapped, so they may execute operations that the source code guards
// against. For example, clang for x86_64 compiles
//
//   if (n > 0.0) { result = std::sqrt(sum / n); } else { result = 0.0; }
//
// into branchless code that always evaluates sum / n and then selects the
// result, which raises FE_INVALID for 0/0 in correct code. With trapping
// enabled, this aborted TestGridTransformRegistrationTest00 (in
// itk::ResourceProbe::GetStandardDeviation()) on macOS, and the ModelMaker and
// MergeModels tests aborted with SIGFPE inside VTK filters on macOS and
// Windows, while the same tests passed on Linux.
// See https://github.com/Slicer/Slicer/issues/9239
//
// Note that on macOS the signal code reported for such a trap is derived from
// the sticky exception status flags and not from the exception that actually
// trapped, so it can be misleading (e.g., FPE_FLTOVF for an invalid operation).
//
// A test executable can opt out of trapping by compiling with
// SLICER_CLI_TEST_DISABLE_FLOATING_POINT_EXCEPTIONS defined (set per target via
// target_compile_definitions() in the test's CMakeLists.txt), for example if
// the test raises benign floating point exceptions in third-party code.
//
// The compiler-based default can be overridden by defining
// SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS to 0 or 1 on the compiler
// command line (for example, set it to 1 for a clang build that uses
// -ffp-exception-behavior=maytrap). The per-test opt-out takes precedence.

#ifndef SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS
# if defined(__GNUC__) && !defined(__clang__) && !defined(__INTEL_COMPILER)
#  define SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS 1
# else
#  define SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS 0
# endif
#endif

#ifdef SLICER_CLI_TEST_DISABLE_FLOATING_POINT_EXCEPTIONS
# undef SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS
# define SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS 0
#endif

#endif
