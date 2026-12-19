#pragma once
#include "Dementia.h"

#if USING( ME_RMLUI )

#include <RmlUi/Core/ObserverPtr.h>
#include <map>
#include <vector>

namespace Rml
{
    class Context;
    class Element;
}

// Focus scopes: linear menu navigation for RmlUi documents, opt-in by markup. A document with no
// scope navigates exactly as RmlUi does by itself (its nav properties).
//
//   <div nav-scope>                 Up/Down go to the previous/next visible, enabled focusable
//                                   inside, in document order, wrapping, across scroll containers
//                                   (scrolled into view). Left/Right never move the focus.
//   <div nav-scope="nowrap">        (or a separate nowrap attribute) stops at the ends instead.
//   data-attrif-nav-scope="expr"    RmlUi's attribute-if view: the region is a scope while expr
//                                   is true (a list, then its details card).
//   nav-order="position"            on a scope or a container inside one: its focusables go by
//                                   their place on screen (top, then left), not document order;
//                                   for windowed lists whose slots are not in row order.
//
// The active scope is the last visible nav-scope, in document order, of the topmost shown
// document that has a scope or something to focus. Focus is held inside it: a press with the
// focus anywhere else lands it there first, so a panel is modal with no extra flag. Landing goes
// to a visible autofocus element in the scope, else the scope's remembered child (the one last
// focused in it), else the first. Memory is kept per element: rows that data-for rebuilds, or a
// reloaded document, start afresh. One exception to the hold: a text field outside the scope that
// the pointer focused keeps Left, Right and Return, and is not taken away by the settle step;
// Up or Down leave it for the scope.
//
// Adjust mode (value rows), with or without a scope:
//
//   nav-adjust                      on a focusable: Accept grabs it (adjust mode); then Up/Down
//                                   change its value (+1 / -1) and Accept or Back let go. Left and
//                                   Right nudge it (-1 / +1) at any time, grabbed or not.
//   A range input (<input type="range">) gets its value stepped directly (its step, clamped to
//   its min and max; a change event follows). Any other element gets an "adjust" event whose
//   "delta" parameter is +1 or -1: data-event-adjust="volume(ev.delta)" binds it.
//   While grabbed the element has the :adjusting pseudo-class. The mode ends by itself when the
//   element loses the focus or is hidden.
//
// Every call takes the context it works on: each in-world surface has its own, with its own
// scopes.
enum class RmlNavKey
{
    Up,
    Down,
    Left,
    Right,
    Accept,
    Back,
};

class RmlNavigation
{
public:
    // A navigation press on InContext. True when it was taken here (moved, landed, or passed on
    // to RmlUi with the scope's rules); false when no scope applies, and the caller handles the
    // key as it always did.
    bool HandleKey( Rml::Context& InContext, RmlNavKey InKey );

    // Focuses the landing element of the active scope. False when there is no active scope or
    // nothing in it to focus. InSkipTextFields passes over text inputs (the settle step).
    bool Land( Rml::Context& InContext, bool InSkipTextFields = false );

    // Run after the context's update, while the context's last input was navigation (a pointer
    // user's frame costs nothing): when the focus has gone (hidden by a data-if swap, or outside
    // the active scope) it lands again in the active scope, so the next press moves instead of
    // landing. Never lands on a text field. A grabbed value is let go when it loses the focus.
    void Settle( Rml::Context& InContext );

    // Which kind of input came last, per context. HandleKey notes navigation on its context;
    // the caller notes the pointer and Tab (which move the focus by their own rules) for every
    // context. Settle only moves the focus in a context whose last input was navigation.
    void NoteOtherInput();
    void NoteNavigationInput( const Rml::Context& InContext ) { GetState( InContext ).LastInputNavigation = true; }
    bool WasLastInputNavigation( const Rml::Context& InContext ) const;

    // Adjust mode: the element grabbed in InContext, or null; letting it go.
    Rml::Element* GetAdjusting( const Rml::Context& InContext ) const;
    void StopAdjusting( const Rml::Context& InContext );
    // Changes InElement's value by InDelta steps: a range input directly, anything else by the
    // adjust event. False when there was nothing to change (a range input already at its end).
    static bool Adjust( Rml::Element& InElement, int InDelta );

    // Drops what is kept for a context that is going away.
    void Forget( const Rml::Context* InContext );

    // The active scope (see above), or null.
    static Rml::Element* FindActiveScope( Rml::Context& InContext );
    // InScope's focusables in navigation order.
    static std::vector<Rml::Element*> GetScopeElements( Rml::Element& InScope );
    // Visible, enabled and focusable by navigation (tab-index: auto, focus: auto).
    static bool IsNavigable( Rml::Element& InElement );
    static bool IsTextField( const Rml::Element& InElement );

private:
    struct Memory
    {
        Rml::ObserverPtr<Rml::Element> Scope;
        Rml::ObserverPtr<Rml::Element> Child;
    };
    struct State
    {
        std::vector<Memory> Memories;
        Rml::ObserverPtr<Rml::Element> Adjusting;
        bool LastInputNavigation = false;
    };
    // True when an adjust-mode rule took InKey.
    bool HandleAdjust( Rml::Context& InContext, Rml::Element* InScope, RmlNavKey InKey );
    State& GetState( const Rml::Context& InContext );
    void Remember( Rml::Context& InContext, Rml::Element& InScope, Rml::Element& InChild );
    Rml::Element* Remembered( Rml::Context& InContext, Rml::Element& InScope );
    bool FocusElement( Rml::Context& InContext, Rml::Element& InScope, Rml::Element& InElement );

    std::map<const Rml::Context*, State> m_states;
};

#endif
