#ifndef DS_EDGE_EDIT_H
#define DS_EDGE_EDIT_H

#include <stddef.h>

/* One undirected edge operation. A batch applies these in array order. */
typedef enum ds_edge_action {
  DS_EDGE_INSERT = 1,
  DS_EDGE_DELETE = 2
} ds_edge_action_t;

typedef struct ds_edge_edit {
  size_t u;
  size_t v;
  ds_edge_action_t action;
} ds_edge_edit_t;

#endif /* DS_EDGE_EDIT_H */
