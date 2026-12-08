#ifndef OT_LAYOUT_GSUB_COMPLEXCHAINLOOKUP_HH
#define OT_LAYOUT_GSUB_COMPLEXCHAINLOOKUP_HH

#include "Common.hh"

namespace OT {
namespace Layout {
namespace GSUB_impl {

/* https://github.com/OpenType/opentype-layout/blob/master/proposals/complex_contextual.md */

struct ChainAction
{
  HBUINT8 chainid, distance;
  HBUINT16 lookup;

  bool sanitize (hb_sanitize_context_t *c) const
  {
    TRACE_SANITIZE (this);
    return_trace (likely (c->check_struct (this)));
  }

  DEFINE_SIZE_STATIC (4);
};

struct ClassNode
{
  HBUINT16 classIndex, chainNode;
  int cmp (unsigned key) const { return key < classIndex ? -1 : key > classIndex ? 1 : 0; }
  DEFINE_SIZE_STATIC (4);
};

struct ChainNode
{
  HBUINT8 actionid;
  Array16Of<NNOffset16To<GSUB_impl::ChainAction>> ChainAction; /* numActions, ChainAction[] */

  using ClassNodes = SortedArray16Of<GSUB_impl::ClassNode>;
  const ClassNodes& ClassNode () const /* numTransitions, ClassNode[] */
  { return StructAfter<ClassNodes> (ChainAction); }

  unsigned next (unsigned classIndex) const
  {
    const auto& classNodes = ClassNode ();
    unsigned i;
    if (classNodes.bfind (classIndex, &i)) return classNodes[i].chainNode;
    if (classNodes.len && classNodes[classNodes.len - 1].classIndex == 0xffff)
      return classNodes[classNodes.len - 1].chainNode;
    return NOT_COVERED;
  }
  bool sanitize (hb_sanitize_context_t *c, unsigned numNodes) const
  {
    if (!c->check_struct (this) || !ChainAction.sanitize (c, this)) return false;
    for (const auto& off : ChainAction)
      if (!off || !(this + off).chainid) return false;
    const auto& classNodes = ClassNode ();
    if (!classNodes.sanitize_shallow (c)) return false;
    for (unsigned i = 0; i < classNodes.len; i++)
      if (classNodes[i].chainNode >= numNodes ||
          (i && classNodes[i - 1].classIndex >= classNodes[i].classIndex)) return false;
    return true;
  }
  DEFINE_SIZE_ARRAY (3, ChainAction);
};

struct ComplexChainLookup1
{
  HBUINT16 SubstFormat;
  NNOffset16To<OT::ClassDef> ClassDef;
  HBUINT8 maxBackup, minBackup, maxLoop, reserved;
  UnsizedArrayOf<HBUINT16> backupNode;

  unsigned backup_node_count () const { return maxBackup - minBackup + 1; }
  using ChainNodeOffsets = Array16Of<NNOffset32To<GSUB_impl::ChainNode>>;
  const ChainNodeOffsets& ChainNode () const /* numNodes, ChainNode[] */
  { return StructAfter<ChainNodeOffsets> (backupNode.as_array (backup_node_count ())); }
  const OT::ClassDef& get_coverage () const { return this + ClassDef; }

  bool sanitize (hb_sanitize_context_t *c) const
  {
    if (!c->check_struct (this) || minBackup > maxBackup || !maxLoop || !ClassDef ||
        !ClassDef.sanitize (c, this) || !backupNode.sanitize (c, backup_node_count ())) return false;
    const auto& chainNodes = ChainNode ();
    if (!chainNodes.sanitize_shallow (c) || !chainNodes.len) return false;
    for (const auto& entry : backupNode.as_array (backup_node_count ())) if (entry >= chainNodes.len) return false;
    for (const auto& off : chainNodes)
      if (!off || !off.sanitize (c, this, (unsigned) chainNodes.len)) return false;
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
    for (const auto& off : ChainNode ())
    {
      const auto& node = this + off;
      for (const auto& a : node.ChainAction)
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

struct ComplexChainLookup
{
  union { HBUINT16 SubstFormat; ComplexChainLookup1 format1; } u;
  template <typename C, typename... Args>
  typename C::return_t dispatch (C *c, Args&&... args) const
  {
    if (!c->may_dispatch (this, &u.SubstFormat)) return c->no_dispatch_return_value ();
    return u.SubstFormat == 1 ? c->dispatch (u.format1, std::forward<Args> (args)...) : c->default_return_value ();
  }
};
} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif
