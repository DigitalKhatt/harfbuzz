#ifndef OT_LAYOUT_GSUB_COMPLEXCHAINSUBST_HH
#define OT_LAYOUT_GSUB_COMPLEXCHAINSUBST_HH

#include "Common.hh"

namespace OT {
namespace Layout {
namespace GSUB_impl {

struct ComplexTransition
{
  HBUINT16 cls, node;
  int cmp (unsigned key) const { return key < cls ? -1 : key > cls ? 1 : 0; }
  DEFINE_SIZE_STATIC (4);
};

struct ComplexNode
{
  HBUINT8 accept;
  Array16Of<NNOffset16To<ChainAction>> actions;
  const SortedArray16Of<ComplexTransition>& transitions () const
  { return StructAfter<SortedArray16Of<ComplexTransition>> (actions); }

  unsigned next (unsigned cls) const
  {
    const auto& edges = transitions ();
    unsigned i;
    if (edges.bfind (cls, &i)) return edges[i].node;
    if (edges.len && edges[edges.len - 1].cls == 0xffff) return edges[edges.len - 1].node;
    return NOT_COVERED;
  }
  bool sanitize (hb_sanitize_context_t *c, unsigned count) const
  {
    if (!c->check_struct (this) || !actions.sanitize (c, this)) return false;
    for (const auto& off : actions)
      if (!off || !(this + off).chainId) return false;
    const auto& edges = transitions ();
    if (!edges.sanitize_shallow (c)) return false;
    for (unsigned i = 0; i < edges.len; i++)
      if (edges[i].node >= count || (i && edges[i - 1].cls >= edges[i].cls)) return false;
    return true;
  }
  DEFINE_SIZE_ARRAY (3, actions);
};

struct ComplexChainFormat1
{
  HBUINT16 format;
  NNOffset16To<ClassDef> classes;
  HBUINT8 maxBackup, minBackup, maxLoop, reserved;
  UnsizedArrayOf<HBUINT16> entries;

  unsigned entry_count () const { return maxBackup - minBackup + 1; }
  using NodeOffsets = Array16Of<NNOffset32To<ComplexNode>>;
  const NodeOffsets& nodes () const
  { return StructAfter<NodeOffsets> (entries.as_array (entry_count ())); }
  const ClassDef& get_coverage () const { return this + classes; }

  bool sanitize (hb_sanitize_context_t *c) const
  {
    if (!c->check_struct (this) || minBackup > maxBackup || !maxLoop || !classes ||
        !classes.sanitize (c, this) || !entries.sanitize (c, entry_count ())) return false;
    const auto& offsets = nodes ();
    if (!offsets.sanitize_shallow (c) || !offsets.len) return false;
    for (const auto& entry : entries.as_array (entry_count ())) if (entry >= offsets.len) return false;
    for (const auto& off : offsets)
      if (!off || !off.sanitize (c, this, (unsigned) offsets.len)) return false;
    return true;
  }

  bool apply (hb_ot_apply_context_t *c) const;
  bool subset (hb_subset_context_t *c) const;
  bool may_have_non_1to1 () const { return false; }
  bool intersects (const hb_set_t *glyphs) const { return get_coverage ().intersects (glyphs); }
  bool would_apply (hb_would_apply_context_t *c) const;
  void collect_variation_indices (hb_collect_variation_indices_context_t *) const {}
  template <typename F> void for_each_lookup (F visit) const
  {
    hb_set_t seen;
    for (const auto& off : nodes ())
    {
      const auto& node = this + off;
      for (const auto& a : node.actions)
      {
        unsigned lookup = (&node + a).lookup;
        if (lookup != 0xffff && !seen.has (lookup)) { seen.add (lookup); visit (lookup); }
      }
    }
  }
  void depend (hb_depend_context_t *c) const
  {
    if (!intersects (&c->parent_active_glyphs ())) return;
    hb_bit_page_t covered;
    covered.init0 ();
    for_each_lookup ([&] (unsigned lookup) {
      if (!c->push_root_active_glyphs ()) return;
      c->recurse (lookup, &covered, 0, 1);
      c->pop_cur_done_glyphs ();
    });
  }
  void closure_lookups (hb_closure_lookups_context_t *c) const
  { for_each_lookup ([&] (unsigned lookup) { c->recurse (lookup); }); }
  void closure (hb_closure_context_t *c) const
  {
    if (!intersects (c->glyphs)) return;
    hb_set_t covered;
    for_each_lookup ([&] (unsigned lookup) {
      auto *active = c->push_cur_active_glyphs ();
      if (!active) return;
      active->set (*c->glyphs);
      c->recurse (lookup, &covered, 0, 1);
      c->pop_cur_done_glyphs ();
    });
  }
  void collect_glyphs (hb_collect_glyphs_context_t *c) const
  {
    get_coverage ().collect_coverage (c->input);
    if (maxBackup) get_coverage ().collect_coverage (c->before);
    get_coverage ().collect_coverage (c->after);
    for_each_lookup ([&] (unsigned lookup) { c->recurse (lookup); });
  }
  DEFINE_SIZE_UNBOUNDED (8);
};

struct ComplexChainSubst
{
  union { HBUINT16 format; ComplexChainFormat1 format1; } u;
  template <typename C, typename... Args>
  typename C::return_t dispatch (C *c, Args&&... args) const
  {
    if (!c->may_dispatch (this, &u.format)) return c->no_dispatch_return_value ();
    return u.format == 1 ? c->dispatch (u.format1, std::forward<Args> (args)...) : c->default_return_value ();
  }
};
} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
