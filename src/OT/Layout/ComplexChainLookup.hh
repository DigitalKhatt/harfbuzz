#ifndef OT_LAYOUT_COMPLEXCHAINLOOKUP_HH
#define OT_LAYOUT_COMPLEXCHAINLOOKUP_HH

#include "../../hb-ot-layout-gsubgpos.hh"

namespace OT {
namespace Layout {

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
  Array16Of<NNOffset16To<Layout::ChainAction>> ChainAction; /* numActions, ChainAction[] */

  using ClassNodes = SortedArray16Of<Layout::ClassNode>;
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

template <typename Format>
struct ComplexChainCommon
{
  const Format& self () const { return *static_cast<const Format *> (this); }
  bool may_have_non_1to1 () const { return false; }
  bool intersects (const hb_set_t *glyphs) const { return self ().get_coverage ().intersects (glyphs); }
  void collect_variation_indices (hb_collect_variation_indices_context_t *) const {}
  void depend (hb_depend_context_t *c) const
  {
    if (!self ().intersects (&c->parent_active_glyphs ())) return;
    hb_bit_page_t covered;
    covered.init0 ();
    self ().for_each_lookup ([&] (unsigned lookup) {
      if (!c->push_root_active_glyphs ()) return;
      c->recurse (lookup, &covered, 0, 1);
      c->pop_cur_done_glyphs ();
    });
  }
  void closure_lookups (hb_closure_lookups_context_t *c) const
  { self ().for_each_lookup ([&] (unsigned lookup) { c->recurse (lookup); }); }
  void closure (hb_closure_context_t *c) const
  {
    if (!self ().intersects (c->glyphs)) return;
    hb_set_t covered;
    self ().for_each_lookup ([&] (unsigned lookup) {
      auto *active = c->push_cur_active_glyphs ();
      if (!active) return;
      active->set (*c->glyphs);
      c->recurse (lookup, &covered, 0, 1);
      c->pop_cur_done_glyphs ();
    });
  }
  void collect_glyphs (hb_collect_glyphs_context_t *c) const
  {
    self ().get_coverage ().collect_coverage (c->input);
    if (self ().maxBackup) self ().get_coverage ().collect_coverage (c->before);
    self ().get_coverage ().collect_coverage (c->after);
    self ().for_each_lookup ([&] (unsigned lookup) { c->recurse (lookup); });
  }
};

struct ComplexChainLookup1 : ComplexChainCommon<ComplexChainLookup1>
{
  HBUINT16 SubstFormat;
  NNOffset16To<OT::ClassDef> ClassDef;
  HBUINT8 maxBackup, minBackup, maxLoop, reserved;
  UnsizedArrayOf<HBUINT16> backupNode;

  unsigned backup_node_count () const { return maxBackup - minBackup + 1; }
  using ChainNodeOffsets = Array16Of<NNOffset32To<Layout::ChainNode>>;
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
  bool would_apply (hb_would_apply_context_t *c) const;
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
  DEFINE_SIZE_UNBOUNDED (8);
};

// DigitalKhatt register extension. All section offsets are subtable-relative.
// Opcode operands and final calls refer to the local lookup map; 0xffff
// denotes a caret in a program or final, and an omitted lookup in that map.
struct ComplexChainSlice
{
  HBUINT32 first;
  HBUINT16 count;
  bool fits (unsigned length) const { return first <= length && count <= length - first; }
  DEFINE_SIZE_STATIC (6);
};
struct RegisterNode { HBUINT16 final; ComplexChainSlice edges; bool is_final () const { return final; } DEFINE_SIZE_STATIC (8); };
struct RegisterEdge
{
  HBUINT16 classIndex, chainNode, program;
  int cmp (unsigned key) const { return key < classIndex ? -1 : key > classIndex ? 1 : 0; }
  DEFINE_SIZE_STATIC (6);
};
struct RegisterOp
{
  enum { SetPosition, CopyPosition, ClearPosition, EmptyHistory, CopyHistory, AppendHistory };
  HBUINT16 opcode, target, operand;
  DEFINE_SIZE_STATIC (6);
};
struct RegisterFinal { HBUINT16 history; ComplexChainSlice calls; DEFINE_SIZE_STATIC (8); };
struct RegisterCall { HBUINT16 lookup, position; DEFINE_SIZE_STATIC (4); };

template <typename Format, typename Edge>
struct ComplexChainMachine : ComplexChainCommon<Format>
{
  const OT::ClassDef& get_coverage () const
  { const auto& t = this->self (); return &t + t.ClassDef; }
  bool subset (hb_subset_context_t *c) const
  {
    const auto& t = this->self ();
    auto *s = c->serializer;
    const unsigned count = unsigned (t.maxBackup) + 1;
    auto *out = s->allocate_size<Format> (Format::min_size + 2 * count);
    if (!out) return false;
    out->SubstFormat = t.SubstFormat; out->maxBackup = t.maxBackup;
    for (unsigned i = 0; i < count; ++i) out->backupNode[i] = t.backupNode[i];
    auto point_to = [&] (HBUINT32& offset, const void *p) {
      return p && s->check_assign (offset, static_cast<const char *> (p) - reinterpret_cast<const char *> (out),
                                   HB_SERIALIZE_ERROR_OFFSET_OVERFLOW);
    };
    hb_sorted_vector_t<hb_codepoint_pair_t> mapping;
    for (unsigned gid = 0; gid < c->plan->num_output_glyphs (); ++gid) {
      hb_codepoint_t old;
      if (c->plan->old_gid_for_new_gid (gid, &old)) {
        unsigned cls = get_coverage ().get_class (old);
        if (cls) mapping.push (hb_pair (gid, cls));
      }
    }
    auto *classes = s->start_embed<OT::ClassDef> ();
    if (mapping.in_error () || !point_to (out->ClassDef, classes) || !classes->serialize (s, mapping.iter ())) return false;
    auto *refs = s->embed (&t + t.lookups);
    if (!point_to (out->lookups, refs)) return false;
    const auto& lookup_map = c->table_tag == HB_OT_TAG_GPOS ? c->plan->gpos_lookups : c->plan->gsub_lookups;
    for (auto& l : refs->as_array ())
      l = lookup_map.has (l) ? lookup_map.get (l) : 0xffff;
    return t.subset_sections (s, *out, point_to);
  }
  template <typename F> void for_each_lookup (F visit) const
  { const auto& t = this->self (); for (unsigned l : (&t + t.lookups)) if (l != 0xffff) visit (l); }
  template <typename T>
  bool array_valid (hb_sanitize_context_t *c, const T& offset) const
  { return offset && offset.sanitize_shallow (c, &this->self ()) && (&this->self () + offset).sanitize_shallow (c); }

  hb_sorted_array_t<const Edge> transitions (unsigned state) const
  {
    const auto& t = this->self ();
    const auto& range = (&t + t.nodes)[state].edges;
    return hb_sorted_array ((&t + t.edges).arrayZ + range.first, (unsigned) range.count);
  }

  bool would_apply (hb_would_apply_context_t *c) const
  {
    const auto& t = this->self ();
    const auto& classes = get_coverage ();
    if (!c->len || !classes.get_class (c->glyphs[0])) return false;
    const auto& states = &t + t.nodes;
    auto accepts = [&] (unsigned state) {
      for (unsigned i = 0; i < c->len; i++) {
        const auto *e = transitions (state).bsearch (classes.get_class (c->glyphs[i]));
        if (!e) break;
        state = e->chainNode;
        if (states[state].is_final ()) return true;
      }
      return false;
    };
    if (c->zero_context || !t.maxBackup) return accepts (t.backupNode[0]);
    hb_set_t active, next;
    for (unsigned left = t.maxBackup;; --left) {
      active.add (t.backupNode[left]);
      if (!left) break;
      next.clear ();
      for (auto s : active.iter ()) for (const auto& e : transitions (s)) next.add (e.chainNode);
      active.set (next);
    }
    for (auto s : active.iter ()) if (accepts (s)) return true;
    return false;
  }
};

struct ComplexChainLookup2 : ComplexChainMachine<ComplexChainLookup2, RegisterEdge>
{
  HBUINT16 SubstFormat, numPositions, numHistories, maxBackup;
  NNOffset32To<OT::ClassDef> ClassDef;
  NNOffset32To<Array16Of<HBUINT16>> lookups;
  NNOffset32To<Array16Of<RegisterNode>> nodes;
  NNOffset32To<Array32Of<RegisterEdge>> edges;
  NNOffset32To<Array16Of<ComplexChainSlice>> programs;
  NNOffset32To<Array32Of<RegisterOp>> operations;
  NNOffset32To<Array16Of<RegisterFinal>> finals;
  NNOffset32To<Array32Of<RegisterCall>> calls;
  UnsizedArrayOf<HBUINT16> backupNode;

  bool sanitize (hb_sanitize_context_t *c) const
  {
    if (!c->check_struct (this) || !ClassDef || !ClassDef.sanitize (c, this) ||
        !backupNode.sanitize (c, unsigned (maxBackup) + 1)) return false;
    if (!array_valid (c, lookups) || !array_valid (c, nodes) || !array_valid (c, edges) ||
        !array_valid (c, programs) || !array_valid (c, operations) || !array_valid (c, finals) ||
        !array_valid (c, calls)) return false;
    const auto& states = this + nodes;
    const auto& jumps = this + edges;
    const auto& code = this + operations;
    const auto& blocks = this + programs;
    const auto& accepting = this + finals;
    const auto& outputs = this + calls;
    if (!states.len || !blocks.len || !accepting.len) return false;
    for (unsigned entry : backupNode.as_array (unsigned (maxBackup) + 1))
      if (entry >= states.len) return false;
    // Require a partition of each flat array. This also bounds validation work
    // when many states refer to the same transition program or final record.
    unsigned next = 0;
    for (const auto& n : states) {
      if (n.final >= accepting.len || n.edges.first != next || !n.edges.fits (jumps.len)) return false;
      unsigned prev = 0;
      for (unsigned j = 0; j < n.edges.count; ++j, ++next) {
        const auto& e = jumps[next];
        if ((j && prev >= e.classIndex) || e.chainNode >= states.len || e.program >= blocks.len) return false;
        prev = e.classIndex;
      }
    }
    if (next != jumps.len) return false;
    next = 0;
    for (const auto& block : blocks) {
      if (block.first != next || !block.fits (code.len)) return false;
      next += block.count;
    }
    if (next != code.len) return false;
    const unsigned references = (this + lookups).len;
    for (const auto& op : code) {
      switch (op.opcode) {
      case RegisterOp::SetPosition: case RegisterOp::ClearPosition:
        if (op.target >= numPositions) return false;
        break;
      case RegisterOp::CopyPosition:
        if (op.target >= numPositions || op.operand >= numPositions) return false;
        break;
      case RegisterOp::EmptyHistory:
        if (op.target >= numHistories) return false;
        break;
      case RegisterOp::CopyHistory:
        if (op.target >= numHistories || op.operand >= numHistories) return false;
        break;
      case RegisterOp::AppendHistory:
        if (op.target >= numHistories || (op.operand != 0xffff && op.operand >= references)) return false;
        break;
      default: return false;
      }
    }
    next = 0;
    for (const auto& f : accepting) {
      if ((f.history != 0xffff && f.history >= numHistories) ||
          f.calls.first != next || !f.calls.fits (outputs.len)) return false;
      next += f.calls.count;
    }
    if (next != outputs.len) return false;
    for (const auto& a : outputs)
      if (a.position >= numPositions || (a.lookup != 0xffff && a.lookup >= references)) return false;
    return true;
  }
  HB_INTERNAL bool apply (hb_ot_apply_context_t *c) const;
  template <typename PointTo>
  bool subset_sections (hb_serialize_context_t *s, ComplexChainLookup2& out, PointTo point_to) const
  {
    out.numPositions = numPositions;
    out.numHistories = numHistories;
    return point_to (out.nodes, s->embed (this + nodes)) && point_to (out.edges, s->embed (this + edges)) &&
           point_to (out.programs, s->embed (this + programs)) && point_to (out.operations, s->embed (this + operations)) &&
           point_to (out.finals, s->embed (this + finals)) && point_to (out.calls, s->embed (this + calls));
  }
  DEFINE_SIZE_UNBOUNDED (40);

};

// Format 3 records the deterministic edge taken on each glyph. A row maps
// every slot in its destination state to a predecessor slot and ordered tags.
struct BacklinkNode
{
  HBUINT16 slotCount, finalSlot;
  ComplexChainSlice edges;
  bool is_final () const { return finalSlot != 0xffff; }
  DEFINE_SIZE_STATIC (10);
};
struct BacklinkEdge
{
  HBUINT16 classIndex, chainNode, row;
  int cmp (unsigned key) const { return key < classIndex ? -1 : key > classIndex ? 1 : 0; }
  DEFINE_SIZE_STATIC (6);
};
struct BacklinkRow { HBUINT16 sourceSlots; ComplexChainSlice links; DEFINE_SIZE_STATIC (8); };
struct Backlink { HBUINT16 predecessor, actionList; DEFINE_SIZE_STATIC (4); };

struct ComplexChainLookup3 : ComplexChainMachine<ComplexChainLookup3, BacklinkEdge>
{
  HBUINT16 SubstFormat, maxBackup;
  NNOffset32To<OT::ClassDef> ClassDef;
  NNOffset32To<Array16Of<HBUINT16>> lookups;
  NNOffset32To<Array16Of<BacklinkNode>> nodes;
  NNOffset32To<Array32Of<BacklinkEdge>> edges;
  NNOffset32To<Array16Of<BacklinkRow>> rows;
  NNOffset32To<Array32Of<Backlink>> links;
  NNOffset32To<Array16Of<ComplexChainSlice>> actionLists;
  NNOffset32To<Array32Of<HBUINT16>> actions;
  UnsizedArrayOf<HBUINT16> backupNode;

  bool sanitize (hb_sanitize_context_t *c) const
  {
    if (!c->check_struct (this) || !ClassDef || !ClassDef.sanitize (c, this) ||
        !backupNode.sanitize (c, unsigned (maxBackup) + 1) || !array_valid (c, lookups) ||
        !array_valid (c, nodes) || !array_valid (c, edges) || !array_valid (c, rows) ||
        !array_valid (c, links) || !array_valid (c, actionLists) || !array_valid (c, actions)) return false;
    const auto& states = this + nodes;
    const auto& jumps = this + edges;
    const auto& paths = this + rows;
    const auto& origins = this + links;
    const auto& lists = this + actionLists;
    const auto& tags = this + actions;
    if (!states.len) return false;
    for (unsigned entry : backupNode.as_array (unsigned (maxBackup) + 1))
      if (entry >= states.len) return false;
    unsigned next = 0;
    for (const auto& n : states) {
      if ((n.is_final () && n.finalSlot >= n.slotCount) ||
          n.edges.first != next || !n.edges.fits (jumps.len)) return false;
      for (unsigned j = 0; j < n.edges.count; ++j, ++next) {
        const auto& e = jumps[next];
        if ((j && jumps[next-1].classIndex >= e.classIndex) || e.chainNode >= states.len ||
            e.row >= paths.len) return false;
        const auto& row = paths[e.row];
        if (row.sourceSlots > n.slotCount || row.links.count != states[e.chainNode].slotCount) return false;
      }
    }
    if (next != jumps.len) return false;
    next = 0;
    for (const auto& row : paths) {
      if (row.links.first != next || !row.links.fits (origins.len)) return false;
      for (unsigned j = 0; j < row.links.count; ++j, ++next)
        if (origins[next].predecessor >= row.sourceSlots || origins[next].actionList >= lists.len) return false;
    }
    if (next != origins.len) return false;
    next = 0;
    for (const auto& list : lists) {
      if (list.first != next || !list.fits (tags.len)) return false;
      next += list.count;
    }
    if (next != tags.len) return false;
    for (unsigned tag : tags) if (tag != 0xffff && tag >= (this + lookups).len) return false;
    return true;
  }

  HB_INTERNAL bool apply (hb_ot_apply_context_t *c) const;
  template <typename PointTo>
  bool subset_sections (hb_serialize_context_t *s, ComplexChainLookup3& out, PointTo point_to) const
  {
    return point_to (out.nodes, s->embed (this + nodes)) && point_to (out.edges, s->embed (this + edges)) &&
           point_to (out.rows, s->embed (this + rows)) && point_to (out.links, s->embed (this + links)) &&
           point_to (out.actionLists, s->embed (this + actionLists)) && point_to (out.actions, s->embed (this + actions));
  }
  DEFINE_SIZE_UNBOUNDED (36);
};

struct ComplexChainLookup
{
  union { HBUINT16 SubstFormat; ComplexChainLookup1 format1; ComplexChainLookup2 format2; ComplexChainLookup3 format3; } u;
  template <typename C, typename... Args>
  typename C::return_t dispatch (C *c, Args&&... args) const
  {
    if (!c->may_dispatch (this, &u.SubstFormat)) return c->no_dispatch_return_value ();
    switch (u.SubstFormat) {
    case 1: return c->dispatch (u.format1, std::forward<Args> (args)...);
    case 2: return c->dispatch (u.format2, std::forward<Args> (args)...);
    case 3: return c->dispatch (u.format3, std::forward<Args> (args)...);
    default: return c->default_return_value ();
    }
  }
};
} // namespace Layout
} // namespace OT
#endif  /* OT_LAYOUT_COMPLEXCHAINLOOKUP_HH */
