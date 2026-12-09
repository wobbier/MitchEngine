#include <doctest/doctest.h>
#include "Dementia.h"
#include "Jobs/ThreadMode.h"

// The HasThreads build capability (Docs/Build-System.md): ME_THREADS. A build without it is always in
// the no-threads mode, whatever SetNoThreads asks; a build with it follows the switch.

TEST_CASE( "No threads: a build without the HasThreads capability is always in the no-threads mode" )
{
    const bool runMode = Jobs::IsNoThreads();
    Jobs::SetNoThreads( false );
    const bool afterOff = Jobs::IsNoThreads();
    Jobs::SetNoThreads( true );
    const bool afterOn = Jobs::IsNoThreads();
    // Back to what the run had (TestMain latches --no-threads the same way).
    Jobs::SetNoThreads( runMode );

    CHECK( afterOn );
#if USING( ME_THREADS ) && !USING( ME_PLATFORM_WEB )
    CHECK_FALSE( afterOff );
#else
    CHECK( afterOff );
    CHECK( runMode );
#endif
}
