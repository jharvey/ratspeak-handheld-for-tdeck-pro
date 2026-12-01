#pragma once
// Settings namespaces that say something about people or places, or hold keys: their texts and
// blobs are sealed while "Encrypt stored data" is on (DataCrypt). Screen, power, battery, clock
// and boot settings are not: the radio needs them before the password is typed.
static const char* const kSealedNs[] = {
    "rs_outbox", "rs_groups", "rs_cpos", "rs_mark", "rs_wpt", "rs_held", "rs_self", "rs_ncon", "rs_geof",
    "rs_sos", "rs_ashare", "rs_wifi", "rs_tcp", "rs_map", "rs_soak", "rs_cot", "rs_ui", "gps", "gpslast",
    "ratdeckpro_id", "rs_game", "rs_chess"};
