/*=========================================================================

  Program:   Slicer
  Language:  C++

  Test that the CLI test driver (itkTestMain.h) traps floating point
  exceptions exactly when SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS
  says that it does. See itkTestMainFloatingPointExceptions.h for details.

=========================================================================*/

#include "itkTestMain.h"

// STD includes
#include <cfenv>
#include <csetjmp>
#include <csignal>
#include <cstdlib>
#include <iostream>
#ifdef _WIN32
# include <float.h>
#endif

namespace
{

#ifdef _WIN32
std::jmp_buf JumpBuffer;
# define SLICER_TEST_SETJMP(buffer) setjmp(buffer)
# define SLICER_TEST_LONGJMP(buffer, value) std::longjmp(buffer, value)
#else
// sigsetjmp/siglongjmp restore the signal mask, so that the signal is not left
// blocked after jumping out of the signal handler.
sigjmp_buf JumpBuffer;
# define SLICER_TEST_SETJMP(buffer) sigsetjmp(buffer, 1)
# define SLICER_TEST_LONGJMP(buffer, value) siglongjmp(buffer, value)
#endif

extern "C" void FloatingPointExceptionSignalHandler(int)
{
  SLICER_TEST_LONGJMP(JumpBuffer, 1);
}

} // end of anonymous namespace

//-----------------------------------------------------------------------------
int itkTestMainFloatingPointExceptionsTest(int, char*[])
{
  const bool trappingRequested = (SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS != 0);

  // The test driver has already been set up at this point: replace the signal
  // handler installed by ITK (which aborts the process) by a handler that
  // reports back to this test.
  void (*previousHandler)(int) = std::signal(SIGFPE, FloatingPointExceptionSignalHandler);

  // Volatile variables prevent the compiler from evaluating the invalid
  // operation at compile time.
  volatile double zero = 0.0;
  volatile double result = 1.0;
  volatile bool trapped = false;
  if (SLICER_TEST_SETJMP(JumpBuffer) == 0)
  {
    result = zero / zero; // raises FE_INVALID
  }
  else
  {
    trapped = true;
#ifdef _WIN32
    _fpreset();
#endif
  }

  std::feclearexcept(FE_ALL_EXCEPT);
  std::signal(SIGFPE, previousHandler);

  std::cout << "SLICER_CLI_TEST_ENABLE_FLOATING_POINT_EXCEPTIONS: " << (trappingRequested ? 1 : 0) << std::endl;
  std::cout << "Invalid floating point operation (0.0 / 0.0) trapped: " << (trapped ? "yes" : "no") << std::endl;
  if (!trapped)
  {
    std::cout << "Result of the invalid floating point operation: " << result << std::endl;
  }

  if (!trappingRequested)
  {
    if (trapped)
    {
      std::cerr << "Floating point exception was trapped, although trapping is expected to be disabled." << std::endl;
      return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
  }

  if (trapped)
  {
    return EXIT_SUCCESS;
  }

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
  std::cerr << "Floating point exception was not trapped, although trapping is expected to be enabled." << std::endl;
  return EXIT_FAILURE;
#else
  // Trapping of floating point exceptions is optional on some architectures
  // (for example, many ARM processors do not implement it), therefore it is
  // not an error if the exception is not trapped.
  std::cout << "Floating point exception trapping is not required on this architecture." << std::endl;
  return EXIT_SUCCESS;
#endif
}

//-----------------------------------------------------------------------------
void RegisterTests()
{
  StringToTestFunctionMap["itkTestMainFloatingPointExceptionsTest"] = itkTestMainFloatingPointExceptionsTest;
}
