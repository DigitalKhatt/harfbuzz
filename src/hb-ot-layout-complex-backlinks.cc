#include "hb-ot-layout-complex.hh"

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {
namespace GSUB_impl {

bool ComplexChainLookup3::apply (hb_ot_apply_context_t *c) const
{
  const auto& classes = get_coverage ();
  const auto& states = this + nodes;
  const auto& paths = this + rows;
  const auto& origins = this + links;
  const auto& lists = this + actionLists;
  const auto& tags = this + actions;
  hb_vector_t<unsigned> trace;
  auto *buffer = c->buffer;
  return run_complex_chain (*this, c, [&] (ComplexChainMatch& match, unsigned state) {
    const auto& glyphs = match.input.glyphs;
    unsigned accepted = 0, slot = 0;
    trace.shrink (0, false);
    for (unsigned j = match.begin; j < glyphs.length; ++j) {
      match.inspected = glyphs[j];
      if (!match.charge (1)) return false;
      auto *e = transitions (state).bsearch (classes.get_class (buffer->info[match.inspected].codepoint));
      if (!e) break;
      trace.push (e->row);
      if (unlikely (trace.in_error ())) { buffer->successful = false; return false; }
      state = e->chainNode;
      const auto& n = states[state];
      if (n.is_final ()) { accepted = trace.length; slot = n.finalSlot; }
      if (!n.edges.count) break;
    }
    if (!accepted || !match.charge (accepted)) return false;
    match.protect ();
    // Resolve only the winning prefix. Reuse its row slots for the action lists.
    for (unsigned j = accepted; j; --j) {
      const auto& row = paths[trace[j - 1]];
      const auto& link = origins[row.links.first + slot];
      trace[j - 1] = link.actionList;
      slot = link.predecessor;
    }
    for (unsigned j = 0; j < accepted; ++j) {
      const auto& list = lists[trace[j]];
      if (!match.charge (list.count)) return false;
      for (unsigned k = 0; k < list.count; ++k)
        if (!match.apply (tags[list.first + k], glyphs[match.begin + j])) {
          buffer->successful = false;
          return false;
        }
    }
    return true;
  });
}

} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
