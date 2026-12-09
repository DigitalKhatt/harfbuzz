#include "hb-ot-layout-complex.hh"

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {
namespace GSUB_impl {

bool ComplexChainLookup2::apply (hb_ot_apply_context_t *c) const
{
  auto *buffer = c->buffer;
  const auto& classes = get_coverage ();
  const auto& states = this + nodes;
  const auto& blocks = this + programs;
  const auto& code = this + operations;
  const auto& accepting = this + finals;
  const auto& outputs = this + calls;
  struct Event { unsigned lookup, raw; };
  struct History { unsigned parent; Event event; };
  hb_vector_t<unsigned> slots[2];
  hb_vector_t<Event> best, ordered;
  hb_vector_t<History> history;
  const unsigned slot_count = unsigned (numPositions) + numHistories;
  for (auto& bank : slots) if (!bank.resize (slot_count)) buffer->successful = false;
  return run_complex_chain (*this, c, [&] (ComplexChainMatch& match, unsigned state) {
    const auto& glyphs = match.input.glyphs;
    unsigned bank = 0, saved = 0;
    bool won = false;
    if (!match.charge (slot_count + 1)) return false;
    for (unsigned i = 0; i < slot_count; ++i) slots[0][i] = slots[1][i] = 0;
    history.shrink (0, false);
    best.shrink (0, false);
    for (unsigned j = match.begin; j < glyphs.length; ++j) {
      const unsigned inspected = match.inspected = glyphs[j];
      if (!match.charge (1)) return false;
      auto *edge = transitions (state).bsearch (classes.get_class (buffer->info[inspected].codepoint));
      if (!edge) break;
      const auto& program = blocks[edge->program];
      if (!match.charge (unsigned (program.count) + slot_count)) return false;
      auto& old = slots[bank];
      bank ^= 1;
      auto& dst = slots[bank];
      if (slot_count) hb_memset (dst.arrayZ, 0, slot_count * sizeof (unsigned));
      for (unsigned k = 0; k < program.count; ++k) {
        const auto& op = code[program.first + k];
        unsigned r = op.target, source = op.operand;
        switch (op.opcode) {
        case RegisterOp::SetPosition: dst[r] = inspected + 1; break;
        case RegisterOp::ClearPosition: dst[r] = 0; break;
        case RegisterOp::CopyPosition: dst[r] = old[source]; break;
        case RegisterOp::EmptyHistory: dst[numPositions + r] = 0; break;
        case RegisterOp::CopyHistory: dst[numPositions + r] = old[numPositions + source]; break;
        case RegisterOp::AppendHistory: {
          unsigned& head = dst[numPositions + r];
          history.push (History{head, {source, inspected}});
          if (unlikely (history.in_error ())) { buffer->successful = false; return false; }
          head = history.length;
          break;
        }
        }
      }
      state = edge->chainNode;
      const auto& n = states[state];
      if (n.final) {
        const auto& f = accepting[n.final];
        if (!match.charge (f.calls.count)) return false;
        won = true;
        saved = f.history == 0xffff ? 0 : dst[numPositions + f.history];
        best.shrink (0, false);
        for (unsigned k = 0; k < f.calls.count; ++k) {
          const auto& a = outputs[f.calls.first + k];
          unsigned target = dst[a.position];
          if (target) best.push (Event{a.lookup, target - 1});
        }
        if (unlikely (best.in_error ())) { buffer->successful = false; return false; }
      }
      if (!n.edges.count) break;
    }
    if (!won) return false;
    match.protect ();
    ordered.shrink (0, false);
    for (; saved; saved = history[saved - 1].parent) {
      if (!match.charge (1)) return false;
      ordered.push (history[saved - 1].event);
    }
    if (unlikely (ordered.in_error ())) { buffer->successful = false; return false; }
    auto apply = [&] (Event e) {
      if (match.apply (e.lookup, e.raw)) return true;
      buffer->successful = false;
      return false;
    };
    for (unsigned k = ordered.length; k; --k) if (!apply (ordered[k - 1])) return false;
    for (auto e : best) if (!apply (e)) return false;
    return true;
  });
}

} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
