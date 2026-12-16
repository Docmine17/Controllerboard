#pragma once

#include "cb-input-processor.h"
#include "cb-mapping.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CB_TYPE_CONTROLLER_VIEW (cb_controller_view_get_type())
G_DECLARE_FINAL_TYPE(CbControllerView, cb_controller_view, CB, CONTROLLER_VIEW, GtkWidget)

GtkWidget *cb_controller_view_new(void);

void cb_controller_view_set_layout(CbControllerView *self,
                                   CbControllerLayout layout);
void cb_controller_view_set_mapping(CbControllerView *self,
                                    const CbMappingConfig *mapping);
void cb_controller_view_set_input_state(CbControllerView *self,
                                        const CbProcessedInputState *state);
void cb_controller_view_set_latched_state(CbControllerView *self,
                                          const bool latched[CB_INPUT_COUNT]);
void cb_controller_view_refresh_mapping(CbControllerView *self);
void cb_controller_view_release_caches(CbControllerView *self);
bool cb_controller_view_get_grip_slot_rect(CbControllerView *self,
                                           graphene_rect_t *out_rect);

G_END_DECLS
