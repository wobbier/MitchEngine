#include <doctest/doctest.h>
#include "Dementia.h"

#if USING( ME_RMLUI )

#include "JSON.h"
#include "UI/Rml/RmlSettings.h"

TEST_CASE( "setting-cycle steps to the next listed value" )
{
    CHECK( RmlSettings::NextCycleValue( json( "Low" ), "Low,Medium,High" ) == json( "Medium" ) );
    CHECK( RmlSettings::NextCycleValue( json( "Medium" ), "Low,Medium,High" ) == json( "High" ) );
}


TEST_CASE( "setting-cycle wraps from the last value to the first" )
{
    CHECK( RmlSettings::NextCycleValue( json( "High" ), "Low,Medium,High" ) == json( "Low" ) );
    CHECK( RmlSettings::NextCycleValue( json( "Only" ), "Only" ) == json( "Only" ) );
}


TEST_CASE( "setting-cycle goes to the first value when the current one is not listed" )
{
    CHECK( RmlSettings::NextCycleValue( json( "Ultra" ), "Low,Medium,High" ) == json( "Low" ) );
    CHECK( RmlSettings::NextCycleValue( json(), "Low,Medium" ) == json( "Low" ) );
}


TEST_CASE( "setting-cycle values parse like the setting action's: numbers and booleans" )
{
    CHECK( RmlSettings::NextCycleValue( json( 0.5 ), "0.25,0.5,1" ) == json( 1 ) );
    CHECK( RmlSettings::NextCycleValue( json( 1 ), "0.25,0.5,1" ) == json( 0.25 ) );
    CHECK( RmlSettings::NextCycleValue( json( false ), "false,true" ) == json( true ) );
}

#endif
