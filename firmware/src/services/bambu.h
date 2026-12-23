#pragma once
// Bambu printer status, relayed by the PC app (which holds the cloud session).
// One state per printer slot. Every call runs on the UI task.
#include "bambu_model.h"

// Stores a "bambu" message from the PC app and publishes the slot on
// Topic::Printer. slot -1 (an older PC app) means the first Bambu printer.
void bambu_set(int slot, const BambuState& st);
// The PC app went away: show every Bambu printer as offline until it reports again.
void bambu_link_lost();
// After the printer list changed: slots that hold a different printer start over.
void bambu_reconfigure();
const BambuState& bambu_state(int slot);
