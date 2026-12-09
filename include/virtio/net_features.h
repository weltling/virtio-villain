/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_FEATURES_H
#define VV_NET_FEATURES_H

#include "virtio/virtio_test.h"

#define NET_FEATURE_BIT(n) ((unsigned __int128)1 << (n))

/* Spec 5.1.3.1: a feature needs all of "all" and one of "any". */
struct net_feature_rule {
    unsigned feature;
    const char *name;
    unsigned __int128 any;
    unsigned __int128 all;
};

#define NET_RULE_ALL(f, req) \
    { VIRTIO_NET_F_##f, #f, 0, NET_FEATURE_BIT(VIRTIO_NET_F_##req) }
#define NET_RULE_ANY(f, a, b) \
    { VIRTIO_NET_F_##f, #f, NET_FEATURE_BIT(VIRTIO_NET_F_##a) | \
      NET_FEATURE_BIT(VIRTIO_NET_F_##b), 0 }

static const struct net_feature_rule net_feature_rules[] = {
    NET_RULE_ALL(GUEST_TSO4, GUEST_CSUM),
    NET_RULE_ALL(GUEST_TSO6, GUEST_CSUM),
    NET_RULE_ANY(GUEST_ECN, GUEST_TSO4, GUEST_TSO6),
    NET_RULE_ALL(GUEST_UFO, GUEST_CSUM),
    NET_RULE_ALL(GUEST_USO4, GUEST_CSUM),
    NET_RULE_ALL(GUEST_USO6, GUEST_CSUM),
    NET_RULE_ALL(HOST_TSO4, CSUM),
    NET_RULE_ALL(HOST_TSO6, CSUM),
    NET_RULE_ANY(HOST_ECN, HOST_TSO4, HOST_TSO6),
    NET_RULE_ALL(HOST_UFO, CSUM),
    NET_RULE_ALL(HOST_USO, CSUM),
    NET_RULE_ALL(CTRL_RX, CTRL_VQ),
    NET_RULE_ALL(CTRL_VLAN, CTRL_VQ),
    NET_RULE_ALL(GUEST_ANNOUNCE, CTRL_VQ),
    NET_RULE_ALL(MQ, CTRL_VQ),
    NET_RULE_ALL(CTRL_MAC_ADDR, CTRL_VQ),
    NET_RULE_ALL(NOTF_COAL, CTRL_VQ),
    NET_RULE_ANY(RSC_EXT, HOST_TSO4, HOST_TSO6),
    NET_RULE_ALL(RSS, CTRL_VQ),
    NET_RULE_ALL(VQ_NOTF_COAL, CTRL_VQ),
    { VIRTIO_NET_F_HASH_TUNNEL, "HASH_TUNNEL",
      NET_FEATURE_BIT(VIRTIO_NET_F_RSS) |
      NET_FEATURE_BIT(VIRTIO_NET_F_HASH_REPORT),
      NET_FEATURE_BIT(VIRTIO_NET_F_CTRL_VQ) },
};

/* Return the first rule that features break, or NULL. */
static inline const struct net_feature_rule *
net_features_violation(unsigned __int128 features)
{
    for (size_t i = 0; i < sizeof(net_feature_rules) /
                           sizeof(net_feature_rules[0]); i++) {
        const struct net_feature_rule *rule = &net_feature_rules[i];
        if (!(features & NET_FEATURE_BIT(rule->feature)))
            continue;
        if ((features & rule->all) != rule->all ||
            (rule->any && !(features & rule->any)))
            return rule;
    }
    return NULL;
}

/* Drop features until every remaining feature has what it requires. */
static inline unsigned __int128 net_features_close(unsigned __int128 features)
{
    const struct net_feature_rule *rule;
    while ((rule = net_features_violation(features)))
        features &= ~NET_FEATURE_BIT(rule->feature);
    return features;
}

#endif
