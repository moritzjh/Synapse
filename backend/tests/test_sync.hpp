#pragma once
// Returns the number of failed checks. `old_schema`: SQL of an older database. `thorough` (synapse_tests --sync) also runs more random exchanges and 2,000 notes.
int test_sync(bool thorough, const char* old_schema);
