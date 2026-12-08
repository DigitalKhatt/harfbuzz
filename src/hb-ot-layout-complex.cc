#include "hb-ot-layout-gsub-table.hh"
#include <algorithm>

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {
namespace GSUB_impl {

bool ComplexChainFormat1::would_apply (hb_would_apply_context_t *c) const
{
  const auto& classes = get_coverage ();
  if (!c->len || !classes.get_class (c->glyphs[0])) return false;
  const auto& offsets = nodes ();
  auto accepts = [&] (unsigned state) {
    for (unsigned i = 0; i < c->len; i++)
    {
      state = (this + offsets[state]).next (classes.get_class (c->glyphs[i]));
      if (state == NOT_COVERED) break;
      if ((this + offsets[state]).accept) return true;
    }
    return false;
  };
  if (c->zero_context || !maxBackup) return !minBackup && accepts (entries[0]);

  // The caller permits unspecified preceding glyphs. Collect the nodes
  // reachable after each legal amount of backup, then test the supplied input.
  hb_set_t states, next;
  for (unsigned left = maxBackup;; --left)
  {
    if (left >= minBackup) states.add (entries[left - minBackup]);
    if (!left) break;
    next.clear ();
    for (auto state : states.iter ())
      for (const auto& edge : (this + offsets[state]).transitions ()) next.add (edge.node);
    states.set (next);
  }
  for (auto state : states.iter ()) if (accepts (state)) return true;
  return false;
}

bool ComplexChainFormat1::apply (hb_ot_apply_context_t *c) const
{
  auto *buffer = c->buffer;
  if (buffer->idx >= buffer->len) return false;
  // A nested invocation can follow a length-changing outer substitution.
  // Normalize indices before recording targets in the combined glyph stream.
  if (buffer->have_output && (buffer->out_len != buffer->idx || buffer->out_info != buffer->info))
    buffer->sync_so_far ();
  const unsigned rawStart = buffer->idx;
  unsigned furthest = rawStart, stalls = 0;
  bool matched = false;
  const auto& classes = get_coverage ();
  const auto& offsets = nodes ();
  auto& iter = c->iter_context;
  hb_vector_t<unsigned> glyphs;
  struct Pending { unsigned chain, lookup, raw; };
  hb_vector_t<Pending> pending;

  auto read_positions = [&] () {
    glyphs.shrink (0, false);
    for (unsigned raw = 0; raw < buffer->len;) {
      iter.reset (raw - 1, 1);
      if (!iter.next ()) break;
      glyphs.push (iter.idx);
      raw = iter.idx + 1;
    }
    if (glyphs.in_error ()) buffer->successful = false;
  };
  auto index_at = [&] (unsigned raw) -> unsigned {
    if (!glyphs.length) return 0;
    return std::lower_bound (glyphs.begin (), glyphs.end (), raw) - glyphs.begin ();
  };
  read_positions ();
  unsigned start = index_at (rawStart);
  while (start < glyphs.length && buffer->successful && !buffer->shaping_failed)
  {
    const unsigned raw = glyphs[start];
    const auto& info = buffer->info[raw];
    if (!(info.mask & c->lookup_mask) || !classes.get_class (info.codepoint))
    { ++start; continue; }
    if (raw >= furthest) { furthest = raw; stalls = 0; }
    else if (++stalls >= maxLoop)
    {
      start = index_at (furthest);
      stalls = 0;
      continue;
    }
    const unsigned backup = hb_min (start, (unsigned) maxBackup);
    if (backup < minBackup) break;
    const unsigned begin = start - backup;
    unsigned state = entries[backup - minBackup], winner = 0, inspected = raw;
    pending.shrink (0, false);
    for (unsigned j = begin; j < glyphs.length; j++)
    {
      if (unlikely (--buffer->max_ops <= 0)) { buffer->shaping_failed = true; return matched; }
      inspected = glyphs[j];
      if (inspected >= furthest) { furthest = inspected; stalls = 0; }
      state = (this + offsets[state]).next (classes.get_class (buffer->info[inspected].codepoint));
      if (state == NOT_COVERED) break;
      const auto& node = this + offsets[state];
      if (node.accept) winner = node.accept;
      for (const auto& off : node.actions)
      {
        const auto& action = &node + off;
        if (unlikely (action.distance > j - begin)) return matched;
        if (unlikely (--buffer->max_ops <= 0)) { buffer->shaping_failed = true; return matched; }
        pending.push (Pending{action.chainId, action.lookup, glyphs[j - action.distance]});
      }
      if (!node.transitions ().len) break;
    }
    if (unlikely (pending.in_error ())) { buffer->successful = false; return matched; }
    if (!winner) { ++start; continue; }
    matched = true;
    buffer->unsafe_to_break (glyphs[begin], inspected + 1);
    unsigned reset = UINT_MAX, last = 0;
    bool called = false, eligibilityChanged = false;
    const auto& gsub = *c->face->table.GSUB->table;
    for (const auto& action : pending) {
      if (action.chain != winner) continue;
      if (action.lookup == 0xffff) { reset = action.raw; continue; }
      if (unlikely (action.lookup >= gsub.get_lookup_count ())) return matched;
      const unsigned type = gsub.get_lookup (action.lookup).effective_type ();
      // The draft leaves remapping following a length change unspecified.
      if (unlikely (type != SubstLookupSubTable::Single && type != SubstLookupSubTable::Alternate))
        return matched;
      if (!buffer->move_to (action.raw)) return matched;
      const auto before = iter.may_skip (buffer->cur ());
      c->recurse (action.lookup);
      if (unlikely (!buffer->successful || buffer->shaping_failed)) return matched;
      eligibilityChanged |= iter.may_skip (buffer->info[action.raw]) != before;
      last = hb_max (last, action.raw);
      called = true;
    }
    const unsigned resume = 1 + (reset != UINT_MAX ? reset : called ? last : raw);
    if (eligibilityChanged) read_positions ();
    start = index_at (resume);
  }
  if (matched) (void) buffer->move_to (buffer->len);
  return matched;
}

bool ComplexChainFormat1::subset (hb_subset_context_t *c) const
{
  // Keep the automaton's class numbers stable as the subset renumbers glyphs.
  // The node offsets are subtable-relative and the action offsets node-relative.
  auto *s = c->serializer;
  const auto& offsets = nodes ();
  unsigned header = 10 + 2 * entry_count () + 4 * offsets.len;
  auto *out = s->allocate_size<ComplexChainFormat1> (header);
  if (!out || !s->check_assign (out->classes, header, HB_SERIALIZE_ERROR_OFFSET_OVERFLOW)) return false;
  out->format = 1;
  out->minBackup = minBackup; out->maxBackup = maxBackup; out->maxLoop = maxLoop;
  for (unsigned i = 0; i < entry_count (); ++i) out->entries[i] = entries[i];
  auto entryArray = out->entries.as_array (entry_count ());
  auto &targets = StructAfter<NodeOffsets> (entryArray);
  targets.len = offsets.len;
  hb_sorted_vector_t<hb_codepoint_pair_t> mapping;
  for (unsigned gid = 0; gid < c->plan->num_output_glyphs (); gid++) {
    hb_codepoint_t old;
    if (c->plan->old_gid_for_new_gid (gid, &old)) {
      unsigned cls = get_coverage ().get_class (old);
      if (cls) mapping.push (hb_pair (gid, cls));
    }
  }
  if (mapping.in_error () || !s->start_embed<ClassDef> ()->serialize (s, mapping.iter ())) return false;
  for (unsigned i = 0; i < offsets.len; i++) {
    const auto& src = this + offsets[i];
    const auto& edges = src.transitions ();
    unsigned n = 0;
    for (const auto& off : src.actions) {
      unsigned l = (&src + off).lookup;
      if (l == 0xffff || c->plan->gsub_lookups.has (l)) ++n;
    }
    const unsigned firstAction = 5 + 2 * n + 4 * edges.len;
    auto *node = s->allocate_size<ComplexNode> (firstAction + 4 * n);
    if (!node) return false;
    targets[i] = reinterpret_cast<char*> (node) - reinterpret_cast<char*> (out);
    node->accept = src.accept;
    node->actions.len = n;
    auto& dest = StructAfter<SortedArray16Of<ComplexTransition>> (node->actions);
    dest.len = edges.len;
    for (unsigned j = 0; j < edges.len; j++) dest[j] = edges[j];
    unsigned j = 0;
    for (const auto& off : src.actions) {
      const auto& a = &src + off;
      if (a.lookup != 0xffff && !c->plan->gsub_lookups.has (a.lookup)) continue;
      if (!s->check_assign (node->actions[j], firstAction + 4 * j, HB_SERIALIZE_ERROR_OFFSET_OVERFLOW)) return false;
      auto& target = node + node->actions[j++];
      target = a;
      if (a.lookup != 0xffff) target.lookup = c->plan->gsub_lookups.get (a.lookup);
    }
  }
  return true;
}
} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
