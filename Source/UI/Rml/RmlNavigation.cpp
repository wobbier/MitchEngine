#include "PCH.h"
#include "UI/Rml/RmlNavigation.h"

#if USING( ME_RMLUI )

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace
{
    // Holds Left and Right at the document while a scope passes them to the focused element: a
    // slider or a text caret still takes them (their listeners run first), the document's
    // spatial navigation (its default action) never sees them.
    class StopSideNavigation final : public Rml::EventListener
    {
    public:
        void ProcessEvent( Rml::Event& InEvent ) final
        {
            const int key = InEvent.GetParameter<int>( "key_identifier", 0 );
            if( key == Rml::Input::KI_LEFT || key == Rml::Input::KI_RIGHT )
            {
                InEvent.StopPropagation();
            }
        }
    };
    StopSideNavigation s_stopSideNavigation;


    bool IsInside( const Rml::Element* InElement, const Rml::Element* InAncestor )
    {
        for( const Rml::Element* element = InElement; element != nullptr; element = element->GetParentNode() )
        {
            if( element == InAncestor )
            {
                return true;
            }
        }
        return false;
    }


    bool WrapsAround( const Rml::Element& InScope )
    {
        return InScope.GetAttribute<Rml::String>( "nav-scope", "" ) != "nowrap" && !InScope.HasAttribute( "nowrap" );
    }


    bool OrdersByPosition( const Rml::Element& InElement )
    {
        return InElement.GetAttribute<Rml::String>( "nav-order", "" ) == "position";
    }


    void SortByPosition( std::vector<Rml::Element*>& InOutElements )
    {
        std::stable_sort( InOutElements.begin(), InOutElements.end(), []( Rml::Element* InA, Rml::Element* InB ) {
            const Rml::Vector2f a = InA->GetAbsoluteOffset( Rml::BoxArea::Border );
            const Rml::Vector2f b = InB->GetAbsoluteOffset( Rml::BoxArea::Border );
            // Within half a pixel counts as one row.
            if( std::fabs( a.y - b.y ) > 0.5f )
            {
                return a.y < b.y;
            }
            return a.x < b.x - 0.5f;
        } );
    }


    // InParent's visible focusables, in document order except under nav-order="position".
    void Collect( Rml::Element& InParent, std::vector<Rml::Element*>& OutElements )
    {
        const int count = InParent.GetNumChildren();
        for( int index = 0; index < count; ++index )
        {
            Rml::Element* child = InParent.GetChild( index );
            if( child == nullptr || !child->IsVisible() )
            {
                continue;
            }
            if( RmlNavigation::IsNavigable( *child ) )
            {
                OutElements.push_back( child );
            }
            if( OrdersByPosition( *child ) )
            {
                std::vector<Rml::Element*> placed;
                Collect( *child, placed );
                SortByPosition( placed );
                OutElements.insert( OutElements.end(), placed.begin(), placed.end() );
            }
            else
            {
                Collect( *child, OutElements );
            }
        }
    }


    // The last visible nav-scope under InElement in document order, and whether anything there
    // can take the focus.
    void FindScope( Rml::Element& InElement, Rml::Element*& OutScope, bool& OutFocusable )
    {
        const int count = InElement.GetNumChildren();
        for( int index = 0; index < count; ++index )
        {
            Rml::Element* child = InElement.GetChild( index );
            if( child == nullptr || !child->IsVisible() )
            {
                continue;
            }
            if( child->HasAttribute( "nav-scope" ) )
            {
                OutScope = child;
            }
            if( !OutFocusable && RmlNavigation::IsNavigable( *child ) )
            {
                OutFocusable = true;
            }
            FindScope( *child, OutScope, OutFocusable );
        }
    }


    // The element of InElements that InFocus is, or is inside: -1 when none.
    int IndexOf( const std::vector<Rml::Element*>& InElements, const Rml::Element* InFocus )
    {
        int found = -1;
        for( int index = 0; index < static_cast<int>( InElements.size() ); ++index )
        {
            // The innermost wins: a focusable row may hold a focusable button.
            if( IsInside( InFocus, InElements[index] ) && ( found < 0 || IsInside( InElements[index], InElements[found] ) ) )
            {
                found = index;
            }
        }
        return found;
    }
}


bool RmlNavigation::IsNavigable( Rml::Element& InElement )
{
    if( !InElement.IsVisible( true ) || InElement.IsPseudoClassSet( "disabled" ) || InElement.HasAttribute( "disabled" ) )
    {
        return false;
    }
    const Rml::Style::ComputedValues& computed = InElement.GetComputedValues();
    return computed.tab_index() == Rml::Style::TabIndex::Auto && computed.focus() == Rml::Style::Focus::Auto;
}


bool RmlNavigation::IsTextField( const Rml::Element& InElement )
{
    if( InElement.GetTagName() == "textarea" )
    {
        return true;
    }
    if( InElement.GetTagName() != "input" )
    {
        return false;
    }
    const Rml::String type = InElement.GetAttribute<Rml::String>( "type", "text" );
    return type == "text" || type == "password";
}


Rml::Element* RmlNavigation::FindActiveScope( Rml::Context& InContext )
{
    // Topmost first: by z-index (a UIDocument's sort order), then the later loaded.
    std::vector<Rml::ElementDocument*> documents;
    for( int index = 0; index < InContext.GetNumDocuments(); ++index )
    {
        Rml::ElementDocument* document = InContext.GetDocument( index );
        if( document != nullptr && document->IsVisible() )
        {
            documents.push_back( document );
        }
    }
    std::reverse( documents.begin(), documents.end() );
    std::stable_sort( documents.begin(), documents.end(), []( Rml::ElementDocument* InA, Rml::ElementDocument* InB ) {
        return InA->GetZIndex() > InB->GetZIndex();
    } );
    for( Rml::ElementDocument* document : documents )
    {
        Rml::Element* scope = nullptr;
        bool focusable = false;
        FindScope( *document, scope, focusable );
        // A document with nothing to focus (a HUD, a caption strip) is passed over; the first
        // that has something decides, scope or not.
        if( scope != nullptr || focusable )
        {
            return scope;
        }
    }
    return nullptr;
}


std::vector<Rml::Element*> RmlNavigation::GetScopeElements( Rml::Element& InScope )
{
    std::vector<Rml::Element*> elements;
    Collect( InScope, elements );
    if( OrdersByPosition( InScope ) )
    {
        SortByPosition( elements );
    }
    return elements;
}


RmlNavigation::State& RmlNavigation::GetState( const Rml::Context& InContext )
{
    return m_states[&InContext];
}


void RmlNavigation::NoteOtherInput()
{
    for( auto& entry : m_states )
    {
        entry.second.LastInputNavigation = false;
    }
}


bool RmlNavigation::WasLastInputNavigation( const Rml::Context& InContext ) const
{
    const auto found = m_states.find( &InContext );
    return found != m_states.end() && found->second.LastInputNavigation;
}


void RmlNavigation::Forget( const Rml::Context* InContext )
{
    if( InContext != nullptr )
    {
        StopAdjusting( *InContext );
    }
    m_states.erase( InContext );
}


void RmlNavigation::Remember( Rml::Context& InContext, Rml::Element& InScope, Rml::Element& InChild )
{
    std::vector<Memory>& memories = GetState( InContext ).Memories;
    memories.erase( std::remove_if( memories.begin(), memories.end(), []( const Memory& InMemory ) { return InMemory.Scope.get() == nullptr; } ), memories.end() );
    for( Memory& memory : memories )
    {
        if( memory.Scope.get() == &InScope )
        {
            memory.Child = InChild.GetObserverPtr();
            return;
        }
    }
    memories.push_back( { InScope.GetObserverPtr(), InChild.GetObserverPtr() } );
}


Rml::Element* RmlNavigation::Remembered( Rml::Context& InContext, Rml::Element& InScope )
{
    for( const Memory& memory : GetState( InContext ).Memories )
    {
        if( memory.Scope.get() == &InScope )
        {
            return memory.Child.get();
        }
    }
    return nullptr;
}


bool RmlNavigation::FocusElement( Rml::Context& InContext, Rml::Element& InScope, Rml::Element& InElement )
{
    if( !InElement.Focus( true ) )
    {
        return false;
    }
    InElement.ScrollIntoView( Rml::ScrollAlignment::Adaptive );
    Remember( InContext, InScope, InElement );
    return true;
}


bool RmlNavigation::Land( Rml::Context& InContext, bool InSkipTextFields )
{
    Rml::Element* scope = FindActiveScope( InContext );
    if( scope == nullptr )
    {
        return false;
    }
    std::vector<Rml::Element*> elements = GetScopeElements( *scope );
    if( InSkipTextFields )
    {
        elements.erase( std::remove_if( elements.begin(), elements.end(), []( Rml::Element* InElement ) { return IsTextField( *InElement ); } ), elements.end() );
    }
    if( elements.empty() )
    {
        return false;
    }
    Rml::Element* target = nullptr;
    for( Rml::Element* element : elements )
    {
        if( element->HasAttribute( "autofocus" ) )
        {
            target = element;
            break;
        }
    }
    if( target == nullptr )
    {
        Rml::Element* remembered = Remembered( InContext, *scope );
        if( remembered != nullptr && std::find( elements.begin(), elements.end(), remembered ) != elements.end() )
        {
            target = remembered;
        }
    }
    if( target == nullptr )
    {
        target = elements.front();
    }
    return FocusElement( InContext, *scope, *target );
}


Rml::Element* RmlNavigation::GetAdjusting( const Rml::Context& InContext ) const
{
    const auto found = m_states.find( &InContext );
    return found != m_states.end() ? found->second.Adjusting.get() : nullptr;
}


void RmlNavigation::StopAdjusting( const Rml::Context& InContext )
{
    const auto found = m_states.find( &InContext );
    if( found == m_states.end() )
    {
        return;
    }
    if( Rml::Element* element = found->second.Adjusting.get() )
    {
        element->SetPseudoClass( "adjusting", false );
    }
    found->second.Adjusting = Rml::ObserverPtr<Rml::Element>();
}


bool RmlNavigation::Adjust( Rml::Element& InElement, int InDelta )
{
    Rml::ElementFormControlInput* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>( &InElement );
    if( input != nullptr && input->GetAttribute<Rml::String>( "type", "" ) == "range" )
    {
        const float minimum = input->GetAttribute<float>( "min", 0.f );
        const float maximum = input->GetAttribute<float>( "max", 100.f );
        float step = std::fabs( input->GetAttribute<float>( "step", 1.f ) );
        if( step <= 0.f )
        {
            step = 1.f;
        }
        const float value = static_cast<float>( std::atof( input->GetValue().c_str() ) );
        const float next = std::clamp( value + static_cast<float>( InDelta ) * step, std::min( minimum, maximum ), std::max( minimum, maximum ) );
        if( next == value )
        {
            return false;
        }
        // The slider sends its change event as it takes the new value attribute.
        input->SetValue( Rml::CreateString( "%g", next ) );
        return true;
    }
    Rml::Dictionary parameters;
    parameters["delta"] = InDelta;
    InElement.DispatchEvent( "adjust", parameters );
    return true;
}


bool RmlNavigation::HandleAdjust( Rml::Context& InContext, Rml::Element* InScope, RmlNavKey InKey )
{
    State& state = GetState( InContext );
    Rml::Element* focus = InContext.GetFocusElement();
    Rml::Element* adjusting = state.Adjusting.get();
    if( adjusting != nullptr && ( adjusting != focus || !IsNavigable( *adjusting ) ) )
    {
        StopAdjusting( InContext );
        adjusting = nullptr;
    }
    if( adjusting != nullptr )
    {
        switch( InKey )
        {
        case RmlNavKey::Up:
        case RmlNavKey::Right: Adjust( *adjusting, 1 ); break;
        case RmlNavKey::Down:
        case RmlNavKey::Left: Adjust( *adjusting, -1 ); break;
        case RmlNavKey::Accept:
        case RmlNavKey::Back: StopAdjusting( InContext ); break;
        }
        return true;
    }
    // A value row with the focus (inside the active scope, when there is one).
    if( focus == nullptr || !focus->HasAttribute( "nav-adjust" ) || !IsNavigable( *focus ) || ( InScope != nullptr && !IsInside( focus, InScope ) ) )
    {
        return false;
    }
    switch( InKey )
    {
    case RmlNavKey::Accept:
        state.Adjusting = focus->GetObserverPtr();
        focus->SetPseudoClass( "adjusting", true );
        if( InScope != nullptr )
        {
            Remember( InContext, *InScope, *focus );
        }
        return true;
    case RmlNavKey::Left:
    case RmlNavKey::Right:
        Adjust( *focus, InKey == RmlNavKey::Right ? 1 : -1 );
        return true;
    default:
        return false;
    }
}


bool RmlNavigation::HandleKey( Rml::Context& InContext, RmlNavKey InKey )
{
    NoteNavigationInput( InContext );
    Rml::Element* scope = FindActiveScope( InContext );
    if( HandleAdjust( InContext, scope, InKey ) )
    {
        return true;
    }
    if( scope == nullptr || InKey == RmlNavKey::Back )
    {
        return false;
    }
    const std::vector<Rml::Element*> elements = GetScopeElements( *scope );
    Rml::Element* focus = InContext.GetFocusElement();
    const int current = IndexOf( elements, focus );
    // A text field with the focus outside the scope is being typed in (the pointer put it
    // there): its caret keys and Return stay its own, and only Up and Down leave it.
    const bool typing = current < 0 && focus != nullptr && IsTextField( *focus ) && IsNavigable( *focus );

    switch( InKey )
    {
    case RmlNavKey::Up:
    case RmlNavKey::Down:
    {
        if( current < 0 )
        {
            // Outside the scope (or nowhere): this press lands the focus.
            Land( InContext );
            return true;
        }
        const int count = static_cast<int>( elements.size() );
        int next = current + ( InKey == RmlNavKey::Down ? 1 : -1 );
        if( next < 0 || next >= count )
        {
            if( !WrapsAround( *scope ) )
            {
                return true;
            }
            next = ( next + count ) % count;
        }
        if( next != current )
        {
            FocusElement( InContext, *scope, *elements[next] );
        }
        return true;
    }
    case RmlNavKey::Left:
    case RmlNavKey::Right:
    {
        // Never moves the focus: a slider or a text caret takes it, nothing else does.
        if( focus == nullptr || ( current < 0 && !typing ) )
        {
            return true;
        }
        Rml::ElementDocument* document = focus->GetOwnerDocument();
        if( document == nullptr )
        {
            return true;
        }
        document->AddEventListener( Rml::EventId::Keydown, &s_stopSideNavigation, false );
        InContext.ProcessKeyDown( InKey == RmlNavKey::Left ? Rml::Input::KI_LEFT : Rml::Input::KI_RIGHT, 0 );
        document->RemoveEventListener( Rml::EventId::Keydown, &s_stopSideNavigation, false );
        return true;
    }
    case RmlNavKey::Accept:
    {
        if( typing )
        {
            InContext.ProcessKeyDown( Rml::Input::KI_RETURN, 0 );
            return true;
        }
        if( current < 0 )
        {
            Land( InContext );
            return true;
        }
        Remember( InContext, *scope, *elements[current] );
        InContext.ProcessKeyDown( Rml::Input::KI_RETURN, 0 );
        return true;
    }
    case RmlNavKey::Back:
        break;
    }
    return false;
}


void RmlNavigation::Settle( Rml::Context& InContext )
{
    // A grabbed value lets go when it loses the focus or is hidden.
    if( Rml::Element* adjusting = GetAdjusting( InContext ) )
    {
        if( InContext.GetFocusElement() != adjusting || !IsNavigable( *adjusting ) )
        {
            StopAdjusting( InContext );
        }
    }
    // A pointer (or Tab) user keeps whatever focus is left: the next press lands. Their frames
    // skip the walk for the scope.
    if( !WasLastInputNavigation( InContext ) )
    {
        return;
    }
    Rml::Element* scope = FindActiveScope( InContext );
    if( scope == nullptr )
    {
        return;
    }
    Rml::Element* focus = InContext.GetFocusElement();
    if( focus != nullptr && focus != focus->GetOwnerDocument() && IsInside( focus, scope ) && IsNavigable( *focus ) )
    {
        Remember( InContext, *scope, *focus );
        return;
    }
    // Someone typing in a text field outside the scope keeps it: a caret key is not a reason to
    // take the field away.
    if( focus != nullptr && IsTextField( *focus ) && IsNavigable( *focus ) )
    {
        return;
    }
    Land( InContext, true );
}

#endif
