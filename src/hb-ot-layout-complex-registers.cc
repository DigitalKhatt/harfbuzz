#include "hb-ot-layout-complex.hh"

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {
namespace GSUB_impl {

bool ComplexChainLookup2::would_apply (hb_would_apply_context_t *c) const
{
  const auto& classes = get_coverage ();
  if (!c->len || !classes.get_class (c->glyphs[0])) return false;
  const auto& states = this + nodes;
  auto accepts = [&] (unsigned state) {
    for (unsigned i = 0; i < c->len; i++) {
      const auto *e = transitions (state).bsearch (classes.get_class (c->glyphs[i]));
      if (!e) break;
      state = e->chainNode;
      if (states[state].final) return true;
    }
    return false;
  };
  if (c->zero_context || !maxBackup) return accepts (backupNode[0]);
  hb_set_t active, next;
  for (unsigned left = maxBackup;; --left) {
    active.add (backupNode[left]);
    if (!left) break;
    next.clear ();
    for (auto s : active.iter ()) for (const auto& e : transitions (s)) next.add (e.chainNode);
    active.set (next);
  }
  for (auto s : active.iter ()) if (accepts (s)) return true;
  return false;
}

bool ComplexChainLookup2::apply (hb_ot_apply_context_t *c) const
{
  bool matched = run (c);
  // A pass can have committed callbacks before exhausting its work budget.
  // Report the incomplete pass even if an earlier match succeeded.
  if (unlikely (c->buffer->in_error ()))
    c->buffer->scratch_flags |= HB_BUFFER_SCRATCH_FLAG_COMPLEX_CHAIN_FAILED;
  return matched;
}

bool ComplexChainLookup2::run (hb_ot_apply_context_t *c) const
{
  auto *buffer = c->buffer;
  if (buffer->idx >= buffer->len) return false;
  ComplexChainInput input (c);
  const auto& glyphs = input.glyphs;
  const auto& classes = get_coverage ();
  const auto& states = this + nodes;
  const auto& blocks = this + programs;
  const auto& code = this + operations;
  const auto& accepting = this + finals;
  const auto& outputs = this + calls;
  const auto& lookup_map = this + lookups;
  struct Event { unsigned lookup, raw; };
  struct History { unsigned parent; Event event; };
  hb_vector_t<unsigned> slots[2];
  hb_vector_t<Event> best, ordered;
  hb_vector_t<History> history;
  auto charge = [&] (unsigned amount) {
    if (unlikely (buffer->max_ops <= 0 || amount >= unsigned (buffer->max_ops))) {
      buffer->successful = false;
      return false;
    }
    buffer->max_ops -= amount;
    return true;
  };
  const unsigned slot_count = unsigned (numPositions) + numHistories;
  for (auto& bank : slots) if (!bank.resize (slot_count)) { buffer->successful = false; return false; }
  bool matched = false;
  while (input.next_span ()) {
    for (unsigned start = 0; start < glyphs.length && buffer->successful;) {
      unsigned raw = glyphs[start];
      if (!classes.get_class (buffer->info[raw].codepoint)) { ++start; continue; }
      unsigned back = hb_min (start, unsigned (maxBackup)), begin = start - back;
      unsigned state = backupNode[back], bank = 0, inspected = raw, saved = 0;
      bool won = false;
      if (!charge (slot_count + 1)) return matched;
      for (unsigned i = 0; i < slot_count; ++i) slots[0][i] = slots[1][i] = 0;
      history.shrink (0, false);
      best.shrink (0, false);
      for (unsigned j = begin; j < glyphs.length; ++j) {
        inspected = glyphs[j];
        if (!charge (1)) return matched;
        auto *edge = transitions (state).bsearch (classes.get_class (buffer->info[inspected].codepoint));
        if (!edge) break;
        const auto& program = blocks[edge->program];
        if (!charge (unsigned (program.count) + slot_count)) return matched;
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
            if (unlikely (history.in_error ())) { buffer->successful = false; return matched; }
            head = history.length;
            break;
          }
          }
        }
        state = edge->chainNode;
        const auto& n = states[state];
        if (n.final) {
          const auto& f = accepting[n.final];
          if (!charge (f.calls.count)) return matched;
          won = true;
          saved = f.history == 0xffff ? 0 : dst[numPositions + f.history];
          best.shrink (0, false);
          for (unsigned k = 0; k < f.calls.count; ++k) {
            const auto& a = outputs[f.calls.first + k];
            unsigned target = dst[a.position];
            if (target) best.push (Event{a.lookup, target - 1});
          }
          if (unlikely (best.in_error ())) { buffer->successful = false; return matched; }
        }
        if (!n.edges.count) break;
      }
      if (!won) { ++start; continue; }
      matched = true;
      // The start of a contextual match also depends on where the previous
      // attempt resumed. Protect its entry boundary; a real backup already
      // includes it. unsafe_to_break marks boundaries after its first glyph.
      unsigned unsafe_begin = begin;
      if (begin && begin == start && inspected > raw) --unsafe_begin;
      buffer->unsafe_to_break (glyphs[unsafe_begin], inspected + 1);
      ordered.shrink (0, false);
      for (; saved; saved = history[saved - 1].parent) {
        if (!charge (1)) return matched;
        ordered.push (history[saved - 1].event);
      }
      if (unlikely (ordered.in_error ())) { buffer->successful = false; return matched; }
      unsigned caret = UINT_MAX, last = 0;
      bool called = false, changed = false;
      auto apply_event = [&] (Event event) {
        if (event.lookup == 0xffff) { caret = event.raw; return true; }
        unsigned lookup = lookup_map[event.lookup];
        // A subset can remove a substitution while its target still determines
        // the implicit resume of the surviving complex lookup.
        called = true;
        last = hb_max (last, event.raw);
        if (lookup == 0xffff) return true;
        const auto& gsub = *c->face->table.GSUB->table;
        if (lookup >= gsub.get_lookup_count ()) return false;
        auto type = gsub.get_lookup (lookup).effective_type ();
        if (type != SubstLookupSubTable::Single && type != SubstLookupSubTable::Alternate) return false;
        if (!charge (1) || !buffer->move_to (event.raw)) return false;
        auto before = c->iter_context.may_skip (buffer->cur ());
        c->recurse (lookup);
        if (!buffer->successful) return false;
        changed |= before != c->iter_context.may_skip (buffer->info[event.raw]);
        return true;
      };
      for (unsigned k = ordered.length; k; --k) if (!apply_event (ordered[k-1])) { buffer->successful = false; return matched; }
      for (auto e : best) if (!apply_event (e)) { buffer->successful = false; return matched; }
      const unsigned resume = 1 + (caret != UINT_MAX ? caret : called ? last : raw);
      if (changed) input.read_positions ();
      start = input.index_at (resume);
    }
  }
  if (matched) (void) buffer->move_to (buffer->len);
  return matched;
}

} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
