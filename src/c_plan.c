#include <nexus.h>
#include <ordo.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_PLAN_NOT_INSTALLED   "it is not installed"
#define C_PLAN_NOT_ENABLED     "it is installed but not enabled"
#define C_PLAN_VERSION_BEFORE  "version "
#define C_PLAN_VERSION_AFTER   " is not installed"
#define C_PLAN_CYCLE_TANGLED   "tangled with "
#define C_PLAN_CYCLE_SEPARATOR ", "
#define C_PLAN_PRIORITY_USES   1U /* a use is tried before the "after" and "before" preferences */
#define C_PLAN_PRIORITY_ORDER  0U

/*
One enabled identifier. The nodes are numbered in identifier order, which is how
Ordo breaks ties. The identifier comes first, for c_path_compare.
*/
typedef struct CPlanNode {
  const char             *identifier;
  const ConcordiaPackage *package; /* NULL when what the profile enables is not installed */
  const char             *version; /* the profile's, may be NULL */
  uint32                  index;   /* in the catalog */
} CPlanNode;

typedef struct CPlan {
  NexusDataArena         *arena;
  NexusDataArena         *scratch;
  const ConcordiaCatalog *catalog;

  CPlanNode *nodes;
  uint32     node_count;
  uint32     node_capacity;

  OrdoEdge *edges;
  uint32    edge_count;
  uint32    edge_capacity;

  ConcordiaIssue *issues;
  uint32          issue_count;
  uint32          issue_capacity;
} CPlan;

static void c_plan_issue_add(CPlan *plan, const ConcordiaIssue *issue) {
  c_list_append(plan->arena, (void **)&plan->issues, &plan->issue_count, &plan->issue_capacity, issue, NEXUS_SIZEOF(*issue));
}

/* Summary: an issue of one package; other and detail may be NULL. */
static void c_plan_issue_report(CPlan *plan, ConcordiaIssueKind kind, boolean is_warning, const char *package, const char *other,
                                const char *detail) {
  ConcordiaIssue issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind       = kind;
  issue.is_warning = is_warning;
  issue.package    = package;
  issue.other      = other;
  issue.detail     = detail;
  c_plan_issue_add(plan, &issue);
}

static void c_plan_edge_add(CPlan *plan, uint32 before, uint32 after, OrdoEdgeKind kind, uint32 priority) {
  OrdoEdge edge;

  edge.from     = before;
  edge.to       = after;
  edge.kind     = kind;
  edge.priority = priority;
  c_list_append(plan->scratch, (void **)&plan->edges, &plan->edge_count, &plan->edge_capacity, &edge, NEXUS_SIZEOF(edge));
}

/* Summary: the number of the node with identifier, or the node count when the profile does not enable it. */
static uint32 c_plan_node_find(const CPlan *plan, const char *identifier) {
  uint32 i;

  for (i = 0U; i < plan->node_count; i++) {
    if (nexus_strings_string_equals(plan->nodes[i].identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: one node per enabled identifier, sorted. Of two references to one identifier the first holds. */
static void c_plan_nodes_collect(CPlan *plan, const ConcordiaProfile *profile) {
  NexusDataArray view;
  CPlanNode      node;
  uint32         i;

  for (i = 0U; i < profile->enabled_count; i++) {
    const ConcordiaReference *reference = &profile->enabled[i];

    if (c_plan_node_find(plan, reference->identifier) < plan->node_count) {
      continue;
    }

    node.identifier = nexus_data_arena_text_copy(plan->arena, reference->identifier, nexus_strings_string_length_get(reference->identifier));
    node.version    = reference->version;
    node.package    = concordia_catalog_package_find(plan->catalog, reference->identifier, reference->version);

    for (node.index = 0U; node.package != NULL && node.index < concordia_catalog_package_count(plan->catalog); node.index++) {
      if (concordia_catalog_package_get(plan->catalog, node.index) == node.package) {
        break;
      }
    }

    c_list_append(plan->scratch, (void **)&plan->nodes, &plan->node_count, &plan->node_capacity, &node, NEXUS_SIZEOF(node));
  }

  if (plan->node_count > 1U) {
    view = nexus_data_array_view_create(plan->nodes, NEXUS_SIZEOF(plan->nodes[0]), plan->node_count);
    nexus_data_array_sort(&view, c_path_compare, NULL);
  }
}

/* Summary: the entries of one array member of a node's manifest; 0 when it has none. */
static uint32 c_plan_entries_get(const CPlanNode *node, const char *member, const NexusJson **out_entries) {
  *out_entries = nexus_json_member_get(node->package->manifest, member);

  return *out_entries == NULL ? 0U : (*out_entries)->count;
}

/*
Summary: the requirement or use entry held against the enabled packages. TRUE
  when the named one is enabled, installed and in range; its node is then in
  out_target, which is the node count when it is not enabled or not installed.
*/
static boolean c_plan_reference_check(const CPlan *plan, const NexusJson *entry, uint32 *out_target, const char **out_range) {
  boolean is_in_range = TRUE;
  uint32  target;

  *out_range = nexus_json_member_text_get(entry, C_MEMBER_VERSION);
  target     = c_plan_node_find(plan, nexus_json_member_text_get(entry, C_MEMBER_ID));

  if (target < plan->node_count && plan->nodes[target].package == NULL) {
    target = plan->node_count;
  }

  *out_target = target;

  if (target == plan->node_count) {
    return FALSE;
  }

  /* The range was checked with the manifest, so it parses. */
  if (*out_range != NULL && !c_version_range_parse(*out_range, plan->nodes[target].package->version, &is_in_range)) {
    NEXUS_PROGRAM_PANIC("the version range \"%s\" of a verified manifest does not parse", *out_range);
  }

  return is_in_range;
}

/* Summary: the edges of one node, and what is wrong with what it requires and uses. FALSE when it cannot load. */
static boolean c_plan_node_link(CPlan *plan, uint32 number) {
  const CPlanNode *node         = &plan->nodes[number];
  boolean          is_available = TRUE;

  const NexusJson *entries;
  const char      *named;
  const char      *range;
  const char      *detail;

  uint32 count;
  uint32 target;
  uint32 i;

  if (node->package == NULL) {
    detail = node->version == NULL ? C_PLAN_NOT_INSTALLED : c_text_join(plan->arena, C_PLAN_VERSION_BEFORE, node->version, C_PLAN_VERSION_AFTER);
    c_plan_issue_report(plan, CIK_MISSING_REQUIREMENT, FALSE, node->identifier, NULL, detail);

    return FALSE;
  }

  count = c_plan_entries_get(node, C_MEMBER_REQUIRES, &entries);

  for (i = 0U; i < count; i++) {
    named = nexus_json_member_text_get(entries->items[i], C_MEMBER_ID);

    if (c_plan_reference_check(plan, entries->items[i], &target, &range)) {
      c_plan_edge_add(plan, target, number, OEK_REQUIRES, 0U);
      continue;
    }

    is_available = FALSE;

    if (target < plan->node_count) {
      c_plan_issue_report(plan, CIK_WRONG_VERSION, FALSE, node->package->identifier, named, range);
      continue;
    }

    detail = range;

    if (c_plan_node_find(plan, named) == plan->node_count && concordia_catalog_package_find(plan->catalog, named, NULL) != NULL) {
      detail = C_PLAN_NOT_ENABLED;
    }

    c_plan_issue_report(plan, CIK_MISSING_REQUIREMENT, FALSE, node->package->identifier, named, detail);
  }

  count = c_plan_entries_get(node, C_MEMBER_USES, &entries);

  for (i = 0U; i < count; i++) {
    named = nexus_json_member_text_get(entries->items[i], C_MEMBER_ID);

    if (c_plan_reference_check(plan, entries->items[i], &target, &range)) {
      c_plan_edge_add(plan, target, number, OEK_PREFERS, C_PLAN_PRIORITY_USES);
    } else if (target < plan->node_count) {
      c_plan_issue_report(plan, CIK_WRONG_VERSION, TRUE, node->package->identifier, named, range);
    }
  }

  count = c_plan_entries_get(node, C_MEMBER_AFTER, &entries);

  for (i = 0U; i < count; i++) {
    target = c_plan_node_find(plan, entries->items[i]->text);

    if (target < plan->node_count) {
      c_plan_edge_add(plan, target, number, OEK_PREFERS, C_PLAN_PRIORITY_ORDER);
    }
  }

  count = c_plan_entries_get(node, C_MEMBER_BEFORE, &entries);

  for (i = 0U; i < count; i++) {
    target = c_plan_node_find(plan, entries->items[i]->text);

    if (target < plan->node_count) {
      c_plan_edge_add(plan, number, target, OEK_PREFERS, C_PLAN_PRIORITY_ORDER);
    }
  }

  return is_available;
}

/* Summary: the tangle's one cycle as "a, b, a", saying so when the node is tangled with it without being on it. */
static const char *c_plan_cycle_describe(const CPlan *plan, const OrdoCycle *cycle, uint32 number) {
  const char *described = plan->nodes[cycle->path[0]].identifier;
  boolean     is_on_it  = FALSE;
  uint32      i;

  for (i = 0U; i < cycle->path_length; i++) {
    is_on_it = is_on_it || cycle->path[i] == number;

    if (i > 0U) {
      described = c_text_join(plan->arena, described, C_PLAN_CYCLE_SEPARATOR, plan->nodes[cycle->path[i]].identifier);
    }
  }

  described = c_text_join(plan->arena, described, C_PLAN_CYCLE_SEPARATOR, plan->nodes[cycle->path[0]].identifier);

  return is_on_it ? described : c_text_join(plan->arena, C_PLAN_CYCLE_TANGLED, described, "");
}

/* Summary: the catalog's issues by package, kind and reason, so that the order of adding does not show. */
static int32 c_plan_issue_compare(const void *left, const void *right, void *user_data) {
  const ConcordiaIssue *first  = (const ConcordiaIssue *)left;
  const ConcordiaIssue *second = (const ConcordiaIssue *)right;
  int32                 order;

  order = c_path_compare((const void *)&first->package, (const void *)&second->package, user_data);

  if (order == 0) {
    order = (int32)first->kind - (int32)second->kind;
  }

  if (order == 0) {
    order = c_path_compare((const void *)&first->detail, (const void *)&second->detail, user_data);
  }

  return order;
}

const ConcordiaPlan *concordia_plan_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile) {
  NexusDataArena scratch;
  NexusDataArray view;

  CPlan           planning;
  ConcordiaIssues refused;
  ConcordiaPlan  *plan;

  OrdoGraph        graph;
  OrdoOrderOptions options;
  OrdoOrder        ordered;

  boolean *is_unavailable;
  uint32  *order;
  uint32   i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && catalog != NULL && profile != NULL, "concordia_plan_compute: NULL argument");

  nexus_data_arena_initialize(&scratch);
  nexus_memory_bytes_clear(&planning, NEXUS_SIZEOF(planning));
  planning.arena   = arena;
  planning.scratch = &scratch;
  planning.catalog = catalog;

  refused = concordia_catalog_issues_get(catalog);

  for (i = 0U; i < refused.count; i++) {
    c_plan_issue_add(&planning, &refused.items[i]);
  }

  if (planning.issue_count > 1U) {
    view = nexus_data_array_view_create(planning.issues, NEXUS_SIZEOF(planning.issues[0]), planning.issue_count);
    nexus_data_array_sort(&view, c_plan_issue_compare, NULL);
  }

  c_plan_nodes_collect(&planning, profile);
  is_unavailable = (boolean *)nexus_data_arena_allocate(&scratch, (uint_large)planning.node_count * NEXUS_SIZEOF(boolean));

  for (i = 0U; i < planning.node_count; i++) {
    is_unavailable[i] = !c_plan_node_link(&planning, i);
  }

  graph.node_count    = planning.node_count;
  graph.priorities    = NULL;
  graph.edge_count    = planning.edge_count;
  graph.edges         = planning.edges;
  options.unavailable = is_unavailable;
  options.wanted      = NULL;
  ordered             = ordo_order_compute(&scratch, &graph, &options);

  for (i = 0U; i < planning.node_count; i++) {
    ConcordiaIssue issue;

    if (ordered.states[i] == ONS_IN_CYCLE) {
      c_plan_issue_report(&planning, CIK_CYCLE, FALSE, planning.nodes[i].identifier, NULL,
                          c_plan_cycle_describe(&planning, &ordered.cycles[ordered.cycle_of[i]], i));
    } else if (ordered.states[i] == ONS_BLOCKED) {
      nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
      issue.kind    = CIK_REQUIREMENT_LEFT_OUT;
      issue.package = planning.nodes[i].identifier;
      issue.other   = planning.nodes[ordered.via[i]].identifier;
      issue.cause   = planning.nodes[ordered.causes[i]].identifier;
      c_plan_issue_add(&planning, &issue);
    }
  }

  order = (uint32 *)nexus_data_arena_allocate(arena, (uint_large)ordered.count * NEXUS_SIZEOF(uint32));

  for (i = 0U; i < ordered.count; i++) {
    order[i] = planning.nodes[ordered.nodes[i]].index;
  }

  plan               = (ConcordiaPlan *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*plan));
  plan->order        = order;
  plan->count        = ordered.count;
  plan->issues.items = planning.issues;
  plan->issues.count = planning.issue_count;

  nexus_data_arena_release(&scratch);

  return plan;
}
