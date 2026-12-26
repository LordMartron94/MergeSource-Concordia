#include <nexus.h>
#include <ordo.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_PLAN_PRIORITY_USES  1U /* a use is tried before the "after" and "before" preferences */
#define C_PLAN_PRIORITY_ORDER 0U

/*
One enabled identifier. The nodes are numbered in identifier order, which is how
Ordo breaks ties. The identifier comes first, for nexus_strings_string_pointer_compare.
*/
typedef struct CPlanNode {
  const char             *identifier;
  const ConcordiaPackage *package;  /* NULL when what the profile enables is not installed */
  uint32                  position; /* in the profile: the later one loses a clash */
  const char             *version;  /* the profile's, may be NULL */
  uint32                  index;    /* in the catalog */
} CPlanNode;

/* One node's requirement of a provided name. */
typedef struct CPlanNeed {
  uint32      node;
  const char *name;
  uint32      provider; /* the node it is ordered after */
} CPlanNeed;

/* One incompatibility, at the newest version an enabled package declares. */
typedef struct CPlanRecord {
  const char          *identifier;
  NexusSemanticVersion version;
  const NexusJson     *entry;
} CPlanRecord;

/*
A requirement that a forced order runs against: "to" still needs "from" but no
longer follows it.
*/
typedef struct CPlanWaiver {
  uint32 from;
  uint32 to;
} CPlanWaiver;

/* Two packages that cannot both load. */
typedef struct CPlanClash {
  uint32      loser;           /* the node count when there is none */
  uint32      other;           /* the node count for a package that is not enabled */
  const char *name;            /* that package's identifier, then */
  const char *incompatibility; /* may be NULL */
  const char *detail;

  const CPlanRecord *record; /* NULL for a clash over a provided name */
} CPlanClash;

/* A settled clash: loser is left out because party loads. */
typedef struct CPlanHold {
  uint32 loser;
  uint32 party;
} CPlanHold;

typedef struct CPlan {
  NexusDataArena         *arena;
  NexusDataArena         *scratch;
  const ConcordiaCatalog *catalog;
  const ConcordiaProfile *profile;

  NexusDataList *nodes;   /* CPlanNode, one for each enabled identifier */
  NexusDataList *edges;   /* OrdoEdge */
  NexusDataList *needs;   /* CPlanNeed */
  NexusDataList *waivers; /* CPlanWaiver */
  NexusDataList *records; /* CPlanRecord */
  NexusDataList *holds;   /* CPlanHold */
  NexusDataList *issues;  /* ConcordiaIssue, in the arena that outlives the plan's computing */
} CPlan;

static uint32 c_plan_node_count(const CPlan *plan) {
  return (uint32)nexus_data_list_length_get(plan->nodes);
}

static CPlanNode *c_plan_node_get(const CPlan *plan, uint32 number) {
  return (CPlanNode *)nexus_data_list_at(plan->nodes, number);
}

static CPlanNeed *c_plan_need_get(const CPlan *plan, uint_large index) {
  return (CPlanNeed *)nexus_data_list_at(plan->needs, index);
}

static const CPlanWaiver *c_plan_waiver_get(const CPlan *plan, uint_large index) {
  return (const CPlanWaiver *)nexus_data_list_at_const(plan->waivers, index);
}

static const OrdoEdge *c_plan_edge_get(const CPlan *plan, uint_large index) {
  return (const OrdoEdge *)nexus_data_list_at_const(plan->edges, index);
}

static const CPlanRecord *c_plan_record_get(const CPlan *plan, uint_large index) {
  return (const CPlanRecord *)nexus_data_list_at_const(plan->records, index);
}

static void c_plan_issue_add(CPlan *plan, const ConcordiaIssue *issue) {
  (void)nexus_data_list_append(plan->issues, issue);
}

/* Summary: an issue of one package; other and detail may be NULL. */
static void c_plan_issue_report(CPlan *plan, ConcordiaIssueKind kind, boolean is_warning, const char *package, const char *other,
                                const char *detail) {
  ConcordiaIssue issue = c_issue_create(kind, package, other, detail);

  issue.is_warning = is_warning;
  c_plan_issue_add(plan, &issue);
}

static void c_plan_edge_add(CPlan *plan, uint32 before, uint32 after, OrdoEdgeKind kind, uint32 priority) {
  OrdoEdge edge;

  edge.from     = before;
  edge.to       = after;
  edge.kind     = kind;
  edge.priority = priority;
  (void)nexus_data_list_append(plan->edges, &edge);
}

/* Summary: the number of the node with identifier, or the node count when the profile does not enable it. */
static uint32 c_plan_node_find(const CPlan *plan, const char *identifier) {
  uint32 i;

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    if (nexus_strings_string_equals(c_plan_node_get(plan, i)->identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: TRUE when the profile forces node "later" to load after node "earlier". */
static boolean c_plan_forced_check(const CPlan *plan, uint32 later, uint32 earlier) {
  return later != earlier && c_profile_override_check(plan->profile, COK_ORDER_AFTER, c_plan_node_get(plan, later)->identifier,
                                                      c_plan_node_get(plan, earlier)->identifier);
}

static void c_plan_waiver_add(CPlan *plan, uint32 needed, uint32 dependent) {
  CPlanWaiver waiver;

  waiver.from = needed;
  waiver.to   = dependent;
  (void)nexus_data_list_append(plan->waivers, &waiver);
}

/* Summary: orders dependent after the needed one it requires, unless the profile forces the two the other way round. */
static void c_plan_requirement_add(CPlan *plan, uint32 needed, uint32 dependent) {
  if (c_plan_forced_check(plan, needed, dependent)) {
    c_plan_waiver_add(plan, needed, dependent);
  } else {
    c_plan_edge_add(plan, needed, dependent, OEK_REQUIRES, 0U);
  }
}

/* Summary: the forced orders between enabled packages, which no preference and no waived requirement runs against. */
static void c_plan_forced_link(CPlan *plan) {
  uint32 i;

  for (i = 0U; i < plan->profile->override_count; i++) {
    const ConcordiaOverride *override = &plan->profile->overrides[i];
    uint32                   later;
    uint32                   earlier;

    if (override->kind != COK_ORDER_AFTER || override->other == NULL) {
      continue;
    }

    later   = c_plan_node_find(plan, override->subject);
    earlier = c_plan_node_find(plan, override->other);

    if (later < c_plan_node_count(plan) && earlier < c_plan_node_count(plan) && later != earlier) {
      c_plan_edge_add(plan, earlier, later, OEK_ORDERS, 0U);
    }
  }
}

/* Summary: one node per enabled identifier, sorted. Of two references to one identifier the first holds. */
static void c_plan_nodes_collect(CPlan *plan, const ConcordiaProfile *profile) {
  CPlanNode node;
  uint32    i;

  for (i = 0U; i < profile->enabled_count; i++) {
    const ConcordiaReference *reference = &profile->enabled[i];

    if (c_plan_node_find(plan, reference->identifier) < c_plan_node_count(plan)) {
      continue;
    }

    node.position   = i;
    node.identifier = nexus_data_arena_text_copy(plan->arena, reference->identifier, nexus_strings_string_length_get(reference->identifier));
    node.version    = reference->version;
    node.package    = concordia_catalog_package_find(plan->catalog, reference->identifier, reference->version);

    for (node.index = 0U; node.package != NULL && node.index < concordia_catalog_package_count(plan->catalog); node.index++) {
      if (concordia_catalog_package_get(plan->catalog, node.index) == node.package) {
        break;
      }
    }

    (void)nexus_data_list_append(plan->nodes, &node);
  }

  nexus_data_list_sort(plan->nodes, nexus_strings_string_pointer_compare, NULL);
}

/* Summary: the entries of one array member of a node's manifest; 0 when it has none. */
static uint32 c_plan_entries_get(const CPlanNode *node, const char *member, const NexusJson **out_entries) {
  *out_entries = nexus_json_member_get(node->package->manifest, member);

  return *out_entries == NULL ? 0U : (*out_entries)->count;
}

/* Summary: the first enabled, installed provider of name at or after from, or the node count. */
static uint32 c_plan_provider_find(const CPlan *plan, const char *name, uint32 from) {
  uint32 i;

  for (i = from; i < c_plan_node_count(plan); i++) {
    if (c_plan_node_get(plan, i)->package != NULL && c_manifest_provision_find(c_plan_node_get(plan, i)->package, name) != NULL) {
      break;
    }
  }

  return i;
}

/* Summary: TRUE when an enabled provider, or any enabled package's "exclusive", says that name is exclusive. */
static boolean c_plan_exclusive_check(const CPlan *plan, const char *name) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (c_manifest_provision_is_exclusive(c_manifest_provision_find(c_plan_node_get(plan, i)->package, name))) {
      return TRUE;
    }
  }

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    if (c_plan_node_get(plan, i)->package != NULL && c_manifest_exclusive_check(c_plan_node_get(plan, i)->package, name)) {
      return TRUE;
    }
  }

  return FALSE;
}

/* Summary: TRUE when the catalog has a package of this identifier. */
static boolean c_plan_installed_check(const CPlan *plan, const char *identifier) {
  uint32 i;

  for (i = 0U; i < concordia_catalog_package_count(plan->catalog); i++) {
    if (nexus_strings_string_equals(concordia_catalog_package_get(plan->catalog, i)->identifier, identifier)) {
      break;
    }
  }

  return i < concordia_catalog_package_count(plan->catalog);
}

/* Summary: why a requirement of a name that no enabled package is or provides is not met. */
static const char *c_plan_missing_describe(const CPlan *plan, const char *name, const char *range) {
  uint32 i;

  if (c_plan_node_find(plan, name) < c_plan_node_count(plan)) {
    return range;
  }

  for (i = 0U; i < concordia_catalog_package_count(plan->catalog); i++) {
    const ConcordiaPackage *package = concordia_catalog_package_get(plan->catalog, i);

    if (nexus_strings_string_equals(package->identifier, name) || c_manifest_provision_find(package, name) != NULL) {
      return "it is installed but not enabled";
    }
  }

  return range;
}

/* Summary: orders a node after every provider of name, where that closes no cycle. */
static void c_plan_providers_follow(CPlan *plan, const char *name, uint32 number) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (i != number) {
      c_plan_edge_add(plan, i, number, OEK_PREFERS, C_PLAN_PRIORITY_USES);
    }
  }
}

/*
Summary: the requirement or use entry held against the enabled packages. TRUE
  when the named one is enabled, installed and in range; its node is then in
  out_target, which is the node count when it is not enabled or not installed.
*/
static boolean c_plan_reference_check(const CPlan *plan, const NexusJson *entry, uint32 *out_target, const char **out_range) {
  uint32 target;

  *out_range = nexus_json_member_text_get(entry, C_MEMBER_VERSION);
  target     = c_plan_node_find(plan, nexus_json_member_text_get(entry, C_MEMBER_ID));

  if (target < c_plan_node_count(plan) && c_plan_node_get(plan, target)->package == NULL) {
    target = c_plan_node_count(plan);
  }

  *out_target = target;

  if (target == c_plan_node_count(plan)) {
    return FALSE;
  }

  return c_version_range_holds(*out_range, c_plan_node_get(plan, target)->package->version);
}

/*
Summary: reports a version range that does not hold. TRUE when the profile
  ignores it, so that the requirement or use is met by the version there is.
*/
static boolean c_plan_version_report(CPlan *plan, boolean is_use, const char *package, const char *named, const char *detail) {
  ConcordiaIssue issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind          = CIK_WRONG_VERSION;
  issue.is_warning    = is_use;
  issue.is_overridden = c_profile_override_check(plan->profile, COK_IGNORE_VERSION, package, named);
  issue.package       = package;
  issue.other         = named;
  issue.detail        = detail;
  c_plan_issue_add(plan, &issue);

  return issue.is_overridden;
}

/* Summary: the edges of one node, and what is wrong with what it requires and uses. FALSE when it cannot load. */
static boolean c_plan_node_link(CPlan *plan, uint32 number) {
  const CPlanNode *node         = c_plan_node_get(plan, number);
  boolean          is_available = TRUE;

  const NexusJson *entries;
  const char      *named;
  const char      *range;
  const char      *detail;

  uint32 count;
  uint32 target;
  uint32 i;

  if (node->package == NULL) {
    detail =
        node->version == NULL ? "it is not installed" : nexus_data_arena_string_format(plan->arena, "version %s is not installed", node->version);
    c_plan_issue_report(plan, CIK_NOT_INSTALLED, FALSE, node->identifier, NULL, detail);

    return FALSE;
  }

  count = c_plan_entries_get(node, C_MEMBER_REQUIRES, &entries);

  for (i = 0U; i < count; i++) {
    boolean is_met_by_package;
    boolean is_package_enabled;
    boolean is_own_provision;
    boolean has_provider;

    named              = nexus_json_member_text_get(entries->items[i], C_MEMBER_ID);
    is_met_by_package  = c_plan_reference_check(plan, entries->items[i], &target, &range);
    is_package_enabled = target < c_plan_node_count(plan);
    is_own_provision   = c_manifest_provision_find(node->package, named) != NULL;
    has_provider       = c_plan_provider_find(plan, named, 0U) < c_plan_node_count(plan);

    if (is_met_by_package) {
      c_plan_requirement_add(plan, target, number);
    } else if (is_package_enabled) {
      /* Enabled at a version out of range: met only where the profile ignores the range. */
      if (c_plan_version_report(plan, FALSE, node->package->identifier, named, range)) {
        c_plan_requirement_add(plan, target, number);
      } else {
        is_available = FALSE;
      }
    } else if (is_own_provision) {
      /* Its own provision meets the requirement; it follows the other providers where it can. */
      if (range != NULL && !c_plan_version_report(plan, FALSE, node->package->identifier, named, C_FAULT_NAME_VERSION)) {
        is_available = FALSE;
      } else {
        c_plan_providers_follow(plan, named, number);
      }
    } else if (!has_provider) {
      /* Nothing enabled is or provides the name. */
      detail = c_plan_missing_describe(plan, named, range);
      c_plan_issue_report(plan, CIK_MISSING_REQUIREMENT, FALSE, node->package->identifier, named, detail);
      is_available = FALSE;
    } else if (range != NULL && !c_plan_version_report(plan, FALSE, node->package->identifier, named, C_FAULT_NAME_VERSION)) {
      /* Others provide the name, but a version range is asked of it and the profile does not ignore that. */
      is_available = FALSE;
    } else {
      /* Others provide the name: which of them it follows is settled once every node is linked. */
      CPlanNeed need;

      need.node     = number;
      need.name     = named;
      need.provider = c_plan_node_count(plan);
      (void)nexus_data_list_append(plan->needs, &need);
    }
  }

  count = c_plan_entries_get(node, C_MEMBER_USES, &entries);

  for (i = 0U; i < count; i++) {
    boolean is_met_by_package;
    boolean is_package_enabled;
    boolean has_provider;

    named              = nexus_json_member_text_get(entries->items[i], C_MEMBER_ID);
    is_met_by_package  = c_plan_reference_check(plan, entries->items[i], &target, &range);
    is_package_enabled = target < c_plan_node_count(plan);
    has_provider       = c_plan_provider_find(plan, named, 0U) < c_plan_node_count(plan);

    if (is_met_by_package) {
      c_plan_edge_add(plan, target, number, OEK_PREFERS, C_PLAN_PRIORITY_USES);
    } else if (is_package_enabled) {
      /* Enabled at a version out of range: followed only where the profile ignores the range. */
      if (c_plan_version_report(plan, TRUE, node->package->identifier, named, range)) {
        c_plan_edge_add(plan, target, number, OEK_PREFERS, C_PLAN_PRIORITY_USES);
      }
    } else if (has_provider) {
      /* Other packages provide the name; a range on it needs the profile's leave. */
      if (range == NULL || c_plan_version_report(plan, TRUE, node->package->identifier, named, C_FAULT_NAME_VERSION)) {
        c_plan_providers_follow(plan, named, number);
      }
    }
  }

  count = c_plan_entries_get(node, C_MEMBER_AFTER, &entries);

  for (i = 0U; i < count; i++) {
    target = c_plan_node_find(plan, entries->items[i]->text);

    if (target < c_plan_node_count(plan)) {
      c_plan_edge_add(plan, target, number, OEK_PREFERS, C_PLAN_PRIORITY_ORDER);
    }
  }

  count = c_plan_entries_get(node, C_MEMBER_BEFORE, &entries);

  for (i = 0U; i < count; i++) {
    target = c_plan_node_find(plan, entries->items[i]->text);

    if (target < c_plan_node_count(plan)) {
      c_plan_edge_add(plan, number, target, OEK_PREFERS, C_PLAN_PRIORITY_ORDER);
    }
  }

  return is_available;
}

/*
Summary: the package the profile chooses to provide name, or the node count when
  it chooses none that is enabled and could: one that provides the name, or one
  that is not installed.
*/
static uint32 c_plan_choice_find(const CPlan *plan, const char *name) {
  uint32 i;

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    if (c_profile_override_check(plan->profile, COK_CHOOSE_PROVIDER, name, c_plan_node_get(plan, i)->identifier) &&
        (c_plan_node_get(plan, i)->package == NULL || c_manifest_provision_find(c_plan_node_get(plan, i)->package, name) != NULL)) {
      break;
    }
  }

  return i;
}

/*
Summary: the provider that a requirement of name is said to wait for when none
  can load: the chosen one of an exclusive name, else the first; the node count
  when the name has none.
*/
static uint32 c_plan_awaited_find(const CPlan *plan, const char *name) {
  uint32 choice = c_plan_exclusive_check(plan, name) ? c_plan_choice_find(plan, name) : c_plan_node_count(plan);

  return choice < c_plan_node_count(plan) ? choice : c_plan_provider_find(plan, name, 0U);
}

/* Summary: the first provider of name that can load and that the profile does not force after node, or the node count. */
static uint32 c_plan_supplier_find(const CPlan *plan, const char *name, uint32 node, const boolean *is_loadable) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (is_loadable[i] && !c_plan_forced_check(plan, i, node)) {
      break;
    }
  }

  return i;
}

/* Summary: the first provider of name that the profile forces after node, of those that can load, or the node count. */
static uint32 c_plan_forced_provider_find(const CPlan *plan, const char *name, uint32 node, const boolean *is_loadable) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (c_plan_forced_check(plan, i, node) && (is_loadable == NULL || is_loadable[i])) {
      break;
    }
  }

  return i;
}

/* Summary: TRUE when the profile forces every provider of name after node, so that none can be ordered before it. */
static boolean c_plan_need_is_waived(const CPlan *plan, const char *name, uint32 node) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (!c_plan_forced_check(plan, i, node)) {
      break;
    }
  }

  return i == c_plan_node_count(plan);
}

/* Summary: the first provider of name that can load, or the node count. */
static uint32 c_plan_loadable_provider_find(const CPlan *plan, const char *name, const boolean *is_loadable) {
  uint32 i;

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (is_loadable[i]) {
      break;
    }
  }

  return i;
}

/*
Summary: which nodes can load: those with no problem of their own whose every
  requirement can be met by one that can. Each need takes the provider that could
  load before its node, so these choices close no cycle. A waived requirement is
  taken as met here and held against the result by c_plan_waivers_check. So is,
  once nothing else grows, a need that one of its providers is forced after.
*/
static void c_plan_loadable_compute(CPlan *plan, const boolean *is_unavailable, const boolean *is_cyclic, boolean *is_loadable) {
  boolean is_relaxed = FALSE;
  boolean is_grown;
  boolean is_met;
  uint32  provider;
  uint32  i;
  uint32  at;

  nexus_memory_bytes_clear(is_loadable, (uint_large)c_plan_node_count(plan) * NEXUS_SIZEOF(boolean));

  for (;;) {
    is_grown = FALSE;

    for (i = 0U; i < c_plan_node_count(plan); i++) {
      if (is_loadable[i] || is_unavailable[i] || is_cyclic[i]) {
        continue;
      }

      is_met = TRUE;

      for (at = 0U; at < nexus_data_list_length_get(plan->edges); at++) {
        const OrdoEdge *edge = c_plan_edge_get(plan, at);

        if (edge->kind == OEK_REQUIRES && edge->to == i) {
          is_met = is_met && is_loadable[edge->from];
        }
      }

      for (at = 0U; at < nexus_data_list_length_get(plan->needs); at++) {
        CPlanNeed *need = c_plan_need_get(plan, at);

        if (need->node != i) {
          continue;
        }

        provider       = c_plan_supplier_find(plan, need->name, i, is_loadable);
        need->provider = provider;
        is_met         = is_met && (provider < c_plan_node_count(plan) || c_plan_need_is_waived(plan, need->name, i) ||
                                    (is_relaxed && c_plan_forced_provider_find(plan, need->name, i, NULL) < c_plan_node_count(plan)));
      }

      is_loadable[i] = is_met;
      is_grown       = is_grown || is_met;
    }

    if (!is_grown) {
      if (is_relaxed) {
        break;
      }

      is_relaxed = TRUE;
    }
  }
}

/*
Summary: the edges of the needs. A node is blocked with the one provider it
  requires, so that is one that can load where there is one; it follows the
  others too where it can.
*/
static void c_plan_needs_link(CPlan *plan, const boolean *is_loadable) {
  uint32 i;

  for (i = 0U; i < nexus_data_list_length_get(plan->needs); i++) {
    const CPlanNeed *need     = c_plan_need_get(plan, i);
    uint32           provider = need->provider;

    /* A node that loads with no supplier does so by a forced order: the edge is that waiver. */
    if (provider == c_plan_node_count(plan) && is_loadable[need->node]) {
      provider = c_plan_forced_provider_find(plan, need->name, need->node, is_loadable);
    }

    if (provider == c_plan_node_count(plan)) {
      provider = c_plan_loadable_provider_find(plan, need->name, is_loadable);
    }

    if (provider == c_plan_node_count(plan)) {
      provider = c_plan_awaited_find(plan, need->name);
    }

    c_plan_requirement_add(plan, provider, need->node);
    c_plan_providers_follow(plan, need->name, need->node);
  }
}

/*
Summary: the first node that loads although what it requires by a waived
  requirement does not, and in out_from what it requires; the node count when
  there is none.
*/
static uint32 c_plan_waivers_check(const CPlan *plan, const boolean *is_loadable, uint32 *out_from) {
  uint32 i;

  for (i = 0U; i < nexus_data_list_length_get(plan->waivers); i++) {
    const CPlanWaiver *waiver = c_plan_waiver_get(plan, i);

    if (is_loadable[waiver->to] && !is_loadable[waiver->from]) {
      *out_from = waiver->from;

      return waiver->to;
    }
  }

  for (i = 0U; i < nexus_data_list_length_get(plan->needs); i++) {
    const CPlanNeed *need = c_plan_need_get(plan, i);

    if (is_loadable[need->node] && c_plan_loadable_provider_find(plan, need->name, is_loadable) == c_plan_node_count(plan)) {
      *out_from = c_plan_awaited_find(plan, need->name);

      return need->node;
    }
  }

  return c_plan_node_count(plan);
}

/* Summary: a package that "number" requires and that cannot load, or the node count. */
static uint32 c_plan_unmet_find(const CPlan *plan, uint32 number, const boolean *is_loadable) {
  uint32 i;

  for (i = 0U; i < nexus_data_list_length_get(plan->edges); i++) {
    const OrdoEdge *edge = c_plan_edge_get(plan, i);

    if (edge->kind == OEK_REQUIRES && edge->to == number && !is_loadable[edge->from]) {
      return edge->from;
    }
  }

  for (i = 0U; i < nexus_data_list_length_get(plan->needs); i++) {
    const CPlanNeed *need = c_plan_need_get(plan, i);

    if (need->node == number && c_plan_loadable_provider_find(plan, need->name, is_loadable) == c_plan_node_count(plan)) {
      return c_plan_awaited_find(plan, need->name);
    }
  }

  return c_plan_node_count(plan);
}

/*
Summary: the root cause of a node not loading, found while the node it fails
  through a waived requirement still counts as loadable. roots holds those found
  before, the node count for every other node.
*/
static uint32 c_plan_root_find(const CPlan *plan, uint32 number, const boolean *is_loadable, const boolean *is_unavailable, const uint32 *roots) {
  uint32 unmet;
  uint32 step;

  /* A cycle of requirements has no root: the walk stops within it. */
  for (step = 0U; step < c_plan_node_count(plan); step++) {
    if (roots[number] < c_plan_node_count(plan)) {
      return roots[number];
    }

    if (is_unavailable[number]) {
      break;
    }

    unmet = c_plan_unmet_find(plan, number, is_loadable);

    if (unmet == c_plan_node_count(plan)) {
      break;
    }

    number = unmet;
  }

  return number;
}

/* Summary: the waived requirements between two packages that load: the forced order each was held against. */
static void c_plan_waivers_report(CPlan *plan, const OrdoNodeState *states) {
  uint32 i;

  for (i = 0U; i < nexus_data_list_length_get(plan->waivers); i++) {
    const CPlanWaiver *waiver    = c_plan_waiver_get(plan, i);
    const char        *needed    = c_plan_node_get(plan, waiver->from)->identifier;
    const char        *dependent = c_plan_node_get(plan, waiver->to)->identifier;
    ConcordiaIssue     issue;

    if (states[waiver->from] != ONS_ORDERED || states[waiver->to] != ONS_ORDERED) {
      continue;
    }

    nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
    issue.kind          = CIK_CYCLE;
    issue.is_overridden = TRUE;
    issue.package       = dependent;
    issue.other         = needed;
    issue.detail        = nexus_data_arena_string_format(plan->arena, "%s, %s, %s", needed, dependent, needed);
    c_plan_issue_add(plan, &issue);
  }
}

/* Summary: every forced order between two packages that load. */
static void c_plan_forced_report(CPlan *plan, const OrdoNodeState *states) {
  uint32 i;

  for (i = 0U; i < plan->profile->override_count; i++) {
    const ConcordiaOverride *override = &plan->profile->overrides[i];
    ConcordiaIssue           issue;
    uint32                   later;
    uint32                   earlier;

    if (override->kind != COK_ORDER_AFTER || override->other == NULL) {
      continue;
    }

    later   = c_plan_node_find(plan, override->subject);
    earlier = c_plan_node_find(plan, override->other);

    if (later == c_plan_node_count(plan) || earlier == c_plan_node_count(plan) || later == earlier || states[later] != ONS_ORDERED ||
        states[earlier] != ONS_ORDERED) {
      continue;
    }

    issue            = c_issue_create(CIK_FORCED_ORDER, c_plan_node_get(plan, later)->identifier, c_plan_node_get(plan, earlier)->identifier, NULL);
    issue.is_warning = TRUE;
    issue.is_overridden = TRUE;
    c_plan_issue_add(plan, &issue);
  }
}

/*
Summary: the member of a node's cycle that it requires and follows on the path,
  or NULL: forcing that one after the node breaks the cycle.
*/
static const char *c_plan_cycle_requirement_find(const CPlan *plan, const OrdoCycle *cycle, uint32 number) {
  uint32 before;
  uint32 i;
  uint32 at;

  for (i = 0U; i < cycle->path_length; i++) {
    before = cycle->path[(i + cycle->path_length - 1U) % cycle->path_length];

    if (cycle->path[i] != number || before == number) {
      continue;
    }

    for (at = 0U; at < nexus_data_list_length_get(plan->edges); at++) {
      const OrdoEdge *edge = c_plan_edge_get(plan, at);

      if (edge->kind == OEK_REQUIRES && edge->from == before && edge->to == number) {
        return c_plan_node_get(plan, before)->identifier;
      }
    }
  }

  return NULL;
}

/*
Summary: marks the nodes that the requirements and forced orders alone put in a
  cycle. They take no part in a clash.
*/
static void c_plan_cycles_mark(CPlan *plan, boolean *is_cyclic) {
  OrdoGraph graph;
  OrdoOrder ordered;
  uint32    i;

  graph.node_count = c_plan_node_count(plan);
  graph.priorities = NULL;
  graph.edge_count = (uint32)nexus_data_list_length_get(plan->edges);
  graph.edges      = (const OrdoEdge *)nexus_data_list_data_get_const(plan->edges);
  ordered          = ordo_order_compute(plan->scratch, &graph, NULL);

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    is_cyclic[i] = ordered.states[i] == ONS_IN_CYCLE;
  }
}

/* Summary: the incompatibilities the enabled packages declare; of one identifier the newest version, else the first. */
static void c_plan_records_collect(CPlan *plan) {
  const NexusJson *entries;
  CPlanRecord      record;
  uint32           count;
  uint32           number;
  uint32           i;
  uint32           at;

  for (number = 0U; number < c_plan_node_count(plan); number++) {
    if (c_plan_node_get(plan, number)->package == NULL) {
      continue;
    }

    count = c_plan_entries_get(c_plan_node_get(plan, number), C_MEMBER_INCOMPATIBILITIES, &entries);

    for (i = 0U; i < count; i++) {
      record.entry      = entries->items[i];
      record.identifier = nexus_json_member_text_get(record.entry, C_MEMBER_ID);

      record.version = c_version_verified_parse(nexus_json_member_text_get(record.entry, C_MEMBER_VERSION));

      for (at = 0U; at < nexus_data_list_length_get(plan->records); at++) {
        if (nexus_strings_string_equals(c_plan_record_get(plan, at)->identifier, record.identifier)) {
          break;
        }
      }

      if (at == nexus_data_list_length_get(plan->records)) {
        (void)nexus_data_list_append(plan->records, &record);
      } else if (record.version > c_plan_record_get(plan, at)->version) {
        *(CPlanRecord *)nexus_data_list_at(plan->records, at) = record;
      }
    }
  }
}

/*
Summary: TRUE when every party of a record loads at a version it names.
  out_latest is then the party enabled last and out_earliest the one enabled
  first.
*/
static boolean c_plan_record_check(const CPlan *plan, const CPlanRecord *record, const boolean *is_loadable, uint32 *out_latest,
                                   uint32 *out_earliest) {
  const NexusJson *parties  = nexus_json_member_get(record->entry, C_MEMBER_PARTIES);
  uint32           latest   = c_plan_node_count(plan);
  uint32           earliest = c_plan_node_count(plan);
  const char      *range;
  uint32           party;
  uint32           i;

  for (i = 0U; i < parties->count; i++) {
    if (!c_plan_reference_check(plan, parties->items[i], &party, &range) || !is_loadable[party]) {
      return FALSE;
    }

    if (latest == c_plan_node_count(plan) || c_plan_node_get(plan, party)->position > c_plan_node_get(plan, latest)->position) {
      latest = party;
    }

    if (earliest == c_plan_node_count(plan) || c_plan_node_get(plan, party)->position < c_plan_node_get(plan, earliest)->position) {
      earliest = party;
    }
  }

  *out_latest   = latest;
  *out_earliest = earliest;

  return TRUE;
}

boolean c_plan_ignored_check(const ConcordiaProfile *profile, const char *incompatibility, const NexusSemanticVersion *version) {
  uint32 i;

  for (i = 0U; i < profile->override_count; i++) {
    const ConcordiaOverride *override = &profile->overrides[i];
    NexusSemanticVersion     one;
    boolean                  holds = FALSE;

    if (override->kind != COK_IGNORE_INCOMPATIBILITY || !nexus_strings_string_equals(override->subject, incompatibility)) {
      continue;
    }

    if (override->other == NULL || version == NULL) {
      return TRUE;
    }

    if (c_version_parse(override->other, &one)) {
      holds = one == *version;
    } else if (!c_version_range_parse(override->other, *version, &holds)) {
      holds = FALSE;
    }

    if (holds) {
      return TRUE;
    }
  }

  return FALSE;
}

boolean c_plan_resolves_check(const ConcordiaPackage *package, const char *incompatibility, const NexusSemanticVersion *version) {
  const NexusJson *entries = nexus_json_member_get(package->manifest, C_MEMBER_RESOLVES);
  uint32           i;

  for (i = 0U; entries != NULL && i < entries->count; i++) {
    if (nexus_strings_string_equals(nexus_json_member_text_get(entries->items[i], C_MEMBER_ID), incompatibility) &&
        (version == NULL || c_version_range_holds(nexus_json_member_text_get(entries->items[i], C_MEMBER_VERSION), *version))) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Summary: the first package by identifier that loads, is not switched off and
  resolves the incompatibility at this version, or the node count.
*/
static uint32 c_plan_resolver_find(const CPlan *plan, const char *incompatibility, const NexusSemanticVersion *version, const boolean *is_loadable) {
  uint32 number;

  for (number = 0U; number < c_plan_node_count(plan); number++) {
    if (is_loadable[number] && !c_profile_override_check(plan->profile, COK_IGNORE_RESOLVER, c_plan_node_get(plan, number)->identifier, NULL) &&
        c_plan_resolves_check(c_plan_node_get(plan, number)->package, incompatibility, version)) {
      break;
    }
  }

  return number;
}

/*
Summary: reports the first package that would load and requires an exclusive name
  of several providers with none chosen and nothing that resolves it, and gives
  its number; the node count when there is none.
*/
static uint32 c_plan_unchosen_report(CPlan *plan, const boolean *is_loadable) {
  ConcordiaIssue issue;
  NexusDataList *candidates;
  uint32         provider;
  uint32         turn;
  uint32         i;

  for (i = 0U; i < nexus_data_list_length_get(plan->needs); i++) {
    const CPlanNeed *need = c_plan_need_get(plan, i);

    if (!is_loadable[need->node] || !c_plan_exclusive_check(plan, need->name) || c_plan_choice_find(plan, need->name) < c_plan_node_count(plan) ||
        c_plan_ignored_check(plan->profile, need->name, NULL) ||
        c_plan_resolver_find(plan, need->name, NULL, is_loadable) < c_plan_node_count(plan)) {
      continue;
    }

    candidates = nexus_data_list_create_in_arena(plan->arena, NEXUS_SIZEOF(const char *), 0U);

    /* Those that can load come first: the first candidate is the one an override is suggested for. */
    for (turn = 0U; turn < 2U; turn++) {
      for (provider = c_plan_provider_find(plan, need->name, 0U); provider < c_plan_node_count(plan);
           provider = c_plan_provider_find(plan, need->name, provider + 1U)) {
        if (is_loadable[provider] == (turn == 0U)) {
          (void)nexus_data_list_append_pointer(candidates, c_plan_node_get(plan, provider)->identifier);
        }
      }
    }

    if (nexus_data_list_length_get(candidates) < 2U) {
      continue;
    }

    nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
    issue.kind            = CIK_PROVIDER_UNCHOSEN;
    issue.package         = c_plan_node_get(plan, need->node)->identifier;
    issue.other           = need->name;
    issue.candidates      = (const char *const *)nexus_data_list_data_get_const(candidates);
    issue.candidate_count = (uint32)nexus_data_list_length_get(candidates);
    c_plan_issue_add(plan, &issue);

    return need->node;
  }

  return c_plan_node_count(plan);
}

/*
Summary: the provider of an exclusive name that the others lose to: the chosen
  one, whether it loads or not, so that no other takes its place; without a
  choice the one enabled first of those that would load, or the node count.
*/
static uint32 c_plan_keeper_find(const CPlan *plan, const char *name, const boolean *is_loadable) {
  uint32 keeper = c_plan_choice_find(plan, name);
  uint32 i;

  if (keeper < c_plan_node_count(plan)) {
    return keeper;
  }

  for (i = c_plan_provider_find(plan, name, 0U); i < c_plan_node_count(plan); i = c_plan_provider_find(plan, name, i + 1U)) {
    if (is_loadable[i] && (keeper == c_plan_node_count(plan) || c_plan_node_get(plan, i)->position < c_plan_node_get(plan, keeper)->position)) {
      keeper = i;
    }
  }

  return keeper;
}

/* Summary: keeps the clash whose loser was enabled first. */
static void c_plan_clash_consider(const CPlan *plan, CPlanClash *clash, const CPlanClash *found) {
  if (clash->loser == c_plan_node_count(plan) || c_plan_node_get(plan, found->loser)->position < c_plan_node_get(plan, clash->loser)->position) {
    *clash = *found;
  }
}

/*
Summary: the next clash among the packages that would load. Settling them in the
  order their losers were enabled lets a package that loses one take no part in
  another.
*/
static CPlanClash c_plan_clash_find(const CPlan *plan, const boolean *is_loadable) {
  CPlanClash clash;
  CPlanClash found;
  uint32     i;

  nexus_memory_bytes_clear(&clash, NEXUS_SIZEOF(clash));
  nexus_memory_bytes_clear(&found, NEXUS_SIZEOF(found));
  clash.loser = c_plan_node_count(plan);

  for (i = 0U; i < nexus_data_list_length_get(plan->records); i++) {
    const CPlanRecord *record   = c_plan_record_get(plan, i);
    const char        *severity = nexus_json_member_text_get(record->entry, C_MEMBER_SEVERITY);

    boolean is_breaking = nexus_strings_string_equals(severity, C_SEVERITY_BREAKS);
    boolean is_holding  = is_breaking && c_plan_record_check(plan, record, is_loadable, &found.loser, &found.other);

    if (!is_holding || c_plan_ignored_check(plan->profile, record->identifier, &record->version) ||
        c_plan_resolver_find(plan, record->identifier, &record->version, is_loadable) < c_plan_node_count(plan)) {
      continue;
    }

    found.incompatibility = record->identifier;
    found.detail          = nexus_json_member_text_get(record->entry, C_MEMBER_REASON);
    found.record          = record;
    c_plan_clash_consider(plan, &clash, &found);
  }

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    const NexusJson *entries;
    uint32           count;
    uint32           at;

    if (!is_loadable[i]) {
      continue;
    }

    count        = c_plan_entries_get(c_plan_node_get(plan, i), C_MEMBER_PROVIDES, &entries);
    found.record = NULL;

    for (at = 0U; at < count; at++) {
      const char *name  = nexus_json_member_text_get(entries->items[at], C_MEMBER_NAME);
      uint32      named = c_plan_node_find(plan, name);

      /*
      No name may be an installed package's: the provider loses, unless that
      package is enabled after it, when it loses as the later of the two.
      */
      if (c_plan_installed_check(plan, name)) {
        boolean is_later = named < c_plan_node_count(plan) && c_plan_node_get(plan, named)->package != NULL &&
                           c_plan_node_get(plan, named)->position > c_plan_node_get(plan, i)->position;

        found.loser           = is_later ? named : i;
        found.other           = is_later ? i : named;
        found.name            = name;
        found.incompatibility = NULL;
        found.detail          = nexus_data_arena_string_format(plan->arena, "%s is both a package and a provided name", name);

        if (!is_later || is_loadable[named]) {
          c_plan_clash_consider(plan, &clash, &found);
        }
      }

      if (!c_plan_exclusive_check(plan, name) || c_plan_ignored_check(plan->profile, name, NULL) ||
          c_plan_resolver_find(plan, name, NULL, is_loadable) < c_plan_node_count(plan)) {
        continue;
      }

      found.other = c_plan_keeper_find(plan, name, is_loadable);

      if (found.other == i) {
        continue;
      }

      found.loser           = i;
      found.incompatibility = name;
      found.detail          = nexus_data_arena_string_format(plan->arena, "only one package may provide %s", name);
      c_plan_clash_consider(plan, &clash, &found);
    }
  }

  return clash;
}

/* Summary: the issue of a clash, for its loser. */
static void c_plan_clash_report(CPlan *plan, const CPlanClash *clash, boolean is_warning, boolean is_overridden, uint32 resolver) {
  ConcordiaIssue issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind            = CIK_INCOMPATIBLE;
  issue.is_warning      = is_warning;
  issue.is_overridden   = is_overridden;
  issue.package         = c_plan_node_get(plan, clash->loser)->identifier;
  issue.other           = clash->other < c_plan_node_count(plan) ? c_plan_node_get(plan, clash->other)->identifier : clash->name;
  issue.incompatibility = clash->incompatibility;
  issue.detail          = clash->detail;

  if (clash->record != NULL) {
    issue.incompatibility_version = nexus_json_member_text_get(clash->record->entry, C_MEMBER_VERSION);
  }

  if (resolver < c_plan_node_count(plan)) {
    issue.resolved_by = c_plan_node_get(plan, resolver)->identifier;
  }

  c_plan_issue_add(plan, &issue);
}

static void c_plan_hold_add(CPlan *plan, uint32 loser, uint32 party) {
  CPlanHold hold;

  hold.loser = loser;
  hold.party = party;
  (void)nexus_data_list_append(plan->holds, &hold);
}

/* Summary: keeps who the loser of a settled clash lost to, of those that loaded then. */
static void c_plan_clash_hold(CPlan *plan, const CPlanClash *clash, const boolean *is_loadable) {
  const NexusJson *parties;
  uint32           party;
  uint32           i;

  if (clash->record != NULL) {
    /* A declared incompatibility: lost to each of its other parties. */
    parties = nexus_json_member_get(clash->record->entry, C_MEMBER_PARTIES);

    for (i = 0U; i < parties->count; i++) {
      party = c_plan_node_find(plan, nexus_json_member_text_get(parties->items[i], C_MEMBER_ID));

      if (party != clash->loser) {
        c_plan_hold_add(plan, clash->loser, party);
      }
    }
  } else if (clash->other < c_plan_node_count(plan) && clash->other != clash->loser && is_loadable[clash->other]) {
    /* A provided name: lost to the other provider, or package of that name, where it loads. */
    c_plan_hold_add(plan, clash->loser, clash->other);
  }
}

/*
Summary: the first loser of a clash that no longer stands, because one it lost to
  is left out, and that has not been taken back before; the node count when there
  is none. Its clash is then forgotten: the issue and what it was held by.
*/
static uint32 c_plan_return(CPlan *plan, const boolean *is_loadable, boolean *has_returned) {
  uint32     loser = c_plan_node_count(plan);
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(plan->holds); i++) {
    const CPlanHold *hold = (const CPlanHold *)nexus_data_list_at_const(plan->holds, i);

    if (!has_returned[hold->loser] && !is_loadable[hold->party]) {
      loser = hold->loser;
      break;
    }
  }

  if (loser == c_plan_node_count(plan)) {
    return loser;
  }

  has_returned[loser] = TRUE;

  /* From the last, so that a removal moves none that is still to be looked at. */
  for (i = nexus_data_list_length_get(plan->holds); i > 0U; i--) {
    if (((const CPlanHold *)nexus_data_list_at_const(plan->holds, i - 1U))->loser == loser) {
      nexus_data_list_remove(plan->holds, i - 1U, NULL);
    }
  }

  for (i = nexus_data_list_length_get(plan->issues); i > 0U; i--) {
    const ConcordiaIssue *issue = (const ConcordiaIssue *)nexus_data_list_at_const(plan->issues, i - 1U);

    if (issue->kind == CIK_INCOMPATIBLE && nexus_strings_string_equals(issue->package, c_plan_node_get(plan, loser)->identifier)) {
      nexus_data_list_remove(plan->issues, i - 1U, NULL);
    }
  }

  return loser;
}

/* Summary: the incompatibilities among what loads that left nothing out. */
static void c_plan_warnings_report(CPlan *plan, const boolean *is_loadable) {
  CPlanClash clash;
  uint32     i;

  nexus_memory_bytes_clear(&clash, NEXUS_SIZEOF(clash));

  for (i = 0U; i < nexus_data_list_length_get(plan->records); i++) {
    const CPlanRecord *record = c_plan_record_get(plan, i);
    boolean            is_broken;
    boolean            is_ignored;
    uint32             resolver;

    if (!c_plan_record_check(plan, record, is_loadable, &clash.loser, &clash.other)) {
      continue;
    }

    clash.incompatibility = record->identifier;
    clash.detail          = nexus_json_member_text_get(record->entry, C_MEMBER_REASON);
    clash.record          = record;
    resolver              = c_plan_resolver_find(plan, record->identifier, &record->version, is_loadable);
    is_ignored            = c_plan_ignored_check(plan->profile, record->identifier, &record->version);

    /* A "breaks" one that nothing resolves loads here only because it is ignored: it was no warning. */
    is_broken = nexus_strings_string_equals(nexus_json_member_text_get(record->entry, C_MEMBER_SEVERITY), C_SEVERITY_BREAKS);
    c_plan_clash_report(plan, &clash, !is_broken || resolver < c_plan_node_count(plan), is_ignored, resolver);
  }

  for (i = 0U; i < c_plan_node_count(plan); i++) {
    const NexusJson *entries;
    uint32           count;
    uint32           resolver;
    uint32           at;
    boolean          is_ignored;

    if (!is_loadable[i]) {
      continue;
    }

    count = c_plan_entries_get(c_plan_node_get(plan, i), C_MEMBER_PROVIDES, &entries);

    for (at = 0U; at < count; at++) {
      const char *name = nexus_json_member_text_get(entries->items[at], C_MEMBER_NAME);

      clash.loser = i;
      clash.other = c_plan_keeper_find(plan, name, is_loadable);
      resolver    = c_plan_resolver_find(plan, name, NULL, is_loadable);

      is_ignored = c_plan_ignored_check(plan->profile, name, NULL);

      /* With the chosen one left out there is nothing that loads beside it. */
      if (clash.other == i || (resolver == c_plan_node_count(plan) && !is_ignored) || !c_plan_exclusive_check(plan, name) ||
          !is_loadable[clash.other]) {
        continue;
      }

      clash.incompatibility = name;
      clash.record          = NULL;
      clash.detail          = nexus_data_arena_string_format(plan->arena, "only one package may provide %s", name);
      c_plan_clash_report(plan, &clash, resolver < c_plan_node_count(plan), is_ignored, resolver);
    }
  }
}

/* Summary: the tangle's one cycle as "a, b, a", saying so when the node is tangled with it without being on it. */
static const char *c_plan_cycle_describe(const CPlan *plan, const OrdoCycle *cycle, uint32 number) {
  const char *described = c_plan_node_get(plan, cycle->path[0])->identifier;
  boolean     is_on_it  = FALSE;
  uint32      i;

  for (i = 0U; i < cycle->path_length; i++) {
    is_on_it = is_on_it || cycle->path[i] == number;

    if (i > 0U) {
      described = nexus_data_arena_string_format(plan->arena, "%s, %s", described, c_plan_node_get(plan, cycle->path[i])->identifier);
    }
  }

  described = nexus_data_arena_string_format(plan->arena, "%s, %s", described, c_plan_node_get(plan, cycle->path[0])->identifier);

  return is_on_it ? described : nexus_data_arena_string_format(plan->arena, "tangled with %s", described);
}

/* Summary: the catalog's issues by package, kind and reason, so that the order of adding does not show. */
static int32 c_plan_issue_compare(const void *left, const void *right, void *user_data) {
  const ConcordiaIssue *first  = (const ConcordiaIssue *)left;
  const ConcordiaIssue *second = (const ConcordiaIssue *)right;
  int32                 order;

  (void)user_data;

  order = nexus_strings_string_compare(first->package, second->package);

  if (order == 0) {
    order = (int32)first->kind - (int32)second->kind;
  }

  if (order == 0) {
    order = nexus_strings_string_compare(first->detail, second->detail);
  }

  return order;
}

const ConcordiaPlan *concordia_plan_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile) {
  NexusDataArena scratch;

  CPlan           planning;
  ConcordiaIssues refused;
  ConcordiaPlan  *plan;

  OrdoGraph        graph;
  OrdoOrderOptions options;
  OrdoOrder        ordered;

  /* Raw arrays: one value for each node, sized once; Ordo reads is_unavailable as a C array. */
  boolean *is_unavailable;
  boolean *is_loadable;
  boolean *is_cyclic;
  boolean *has_returned;
  uint32  *blockers;
  uint32  *roots;
  uint32  *order;
  uint32   i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && catalog != NULL && profile != NULL, "concordia_plan_compute: NULL argument");

  nexus_data_arena_initialize(&scratch);
  planning.arena   = arena;
  planning.scratch = &scratch;
  planning.catalog = catalog;
  planning.profile = profile;
  planning.nodes   = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CPlanNode), 0U);
  planning.edges   = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(OrdoEdge), 0U);
  planning.needs   = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CPlanNeed), 0U);
  planning.waivers = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CPlanWaiver), 0U);
  planning.records = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CPlanRecord), 0U);
  planning.holds   = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CPlanHold), 0U);
  planning.issues  = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);

  refused = concordia_catalog_issues_get(catalog);

  for (i = 0U; i < refused.count; i++) {
    c_plan_issue_add(&planning, &refused.items[i]);
  }

  nexus_data_list_sort(planning.issues, c_plan_issue_compare, NULL);

  c_plan_nodes_collect(&planning, profile);
  c_plan_forced_link(&planning);
  is_unavailable = (boolean *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(boolean));
  blockers       = (uint32 *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(uint32));
  roots          = (uint32 *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(uint32));

  for (i = 0U; i < c_plan_node_count(&planning); i++) {
    is_unavailable[i] = !c_plan_node_link(&planning, i);
    blockers[i]       = c_plan_node_count(&planning);
    roots[i]          = c_plan_node_count(&planning);
  }

  is_loadable  = (boolean *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(boolean));
  is_cyclic    = (boolean *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(boolean));
  has_returned = (boolean *)nexus_data_arena_allocate(&scratch, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(boolean));
  nexus_memory_bytes_clear(has_returned, (uint_large)c_plan_node_count(&planning) * NEXUS_SIZEOF(boolean));
  c_plan_cycles_mark(&planning, is_cyclic);
  c_plan_records_collect(&planning);

  for (;;) {
    CPlanClash clash;

    uint32 refused_node;

    uint32 blocked_node;
    uint32 blocker = 0U;
    uint32 revived;

    c_plan_loadable_compute(&planning, is_unavailable, is_cyclic, is_loadable);
    revived = c_plan_return(&planning, is_loadable, has_returned);

    if (revived < c_plan_node_count(&planning)) {
      is_unavailable[revived] = FALSE;

      /* What a forced order left out may load again with it: those are looked at anew. */
      for (i = 0U; i < c_plan_node_count(&planning); i++) {
        if (blockers[i] < c_plan_node_count(&planning)) {
          is_unavailable[i] = FALSE;
          blockers[i]       = c_plan_node_count(&planning);
          roots[i]          = c_plan_node_count(&planning);
        }
      }

      continue;
    }

    blocked_node = c_plan_waivers_check(&planning, is_loadable, &blocker);

    if (blocked_node < c_plan_node_count(&planning)) {
      roots[blocked_node]          = c_plan_root_find(&planning, blocker, is_loadable, is_unavailable, roots);
      is_unavailable[blocked_node] = TRUE;
      blockers[blocked_node]       = blocker;
      continue;
    }

    refused_node = c_plan_unchosen_report(&planning, is_loadable);

    if (refused_node < c_plan_node_count(&planning)) {
      is_unavailable[refused_node] = TRUE;
      continue;
    }

    clash = c_plan_clash_find(&planning, is_loadable);

    if (clash.loser == c_plan_node_count(&planning)) {
      break;
    }

    c_plan_clash_report(&planning, &clash, FALSE, FALSE, c_plan_node_count(&planning));
    c_plan_clash_hold(&planning, &clash, is_loadable);
    is_unavailable[clash.loser] = TRUE;
  }

  c_plan_needs_link(&planning, is_loadable);

  graph.node_count    = c_plan_node_count(&planning);
  graph.priorities    = NULL;
  graph.edge_count    = (uint32)nexus_data_list_length_get(planning.edges);
  graph.edges         = (const OrdoEdge *)nexus_data_list_data_get_const(planning.edges);
  options.unavailable = is_unavailable;
  options.wanted      = NULL;
  ordered             = ordo_order_compute(&scratch, &graph, &options);

  for (i = 0U; i < c_plan_node_count(&planning); i++) {
    ConcordiaIssue issue;
    uint32         via = blockers[i];
    uint32         cause;

    if (ordered.states[i] == ONS_IN_CYCLE) {
      const OrdoCycle *cycle = &ordered.cycles[ordered.cycle_of[i]];

      nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
      issue.kind    = CIK_CYCLE;
      issue.package = c_plan_node_get(&planning, i)->identifier;
      issue.other   = c_plan_cycle_requirement_find(&planning, cycle, i);
      issue.detail  = c_plan_cycle_describe(&planning, cycle, i);
      c_plan_issue_add(&planning, &issue);
      continue;
    }

    if (ordered.states[i] == ONS_BLOCKED) {
      via = ordered.via[i];
    }

    if (via == c_plan_node_count(&planning)) {
      continue;
    }

    /* The root cause, past what was left out through a waived requirement. */
    cause = ordered.states[i] == ONS_BLOCKED ? ordered.causes[i] : i;

    if (roots[cause] < c_plan_node_count(&planning)) {
      cause = roots[cause];
    }

    nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
    issue.kind    = CIK_REQUIREMENT_LEFT_OUT;
    issue.package = c_plan_node_get(&planning, i)->identifier;
    issue.other   = c_plan_node_get(&planning, via)->identifier;
    issue.cause   = c_plan_node_get(&planning, cause)->identifier;
    c_plan_issue_add(&planning, &issue);
  }

  c_plan_waivers_report(&planning, ordered.states);
  c_plan_forced_report(&planning, ordered.states);
  c_plan_warnings_report(&planning, is_loadable);

  order = (uint32 *)nexus_data_arena_allocate(arena, (uint_large)ordered.count * NEXUS_SIZEOF(uint32));

  for (i = 0U; i < ordered.count; i++) {
    order[i] = c_plan_node_get(&planning, ordered.nodes[i])->index;
  }

  plan               = (ConcordiaPlan *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*plan));
  plan->order        = order;
  plan->count        = ordered.count;
  plan->issues.items = (const ConcordiaIssue *)nexus_data_list_data_get_const(planning.issues);
  plan->issues.count = (uint32)nexus_data_list_length_get(planning.issues);

  nexus_data_arena_release(&scratch);

  return plan;
}
