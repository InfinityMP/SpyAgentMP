# libjuice 1.7.6 (vendored)

https://github.com/paullouisageneau/libjuice, tag v1.7.6 (source zip SHA-256 94ec3f59ec6a6015e82317c5b191484695d998f2288ec98a8d63615e8a202310).
Only src/, include/juice/juice.h and LICENSE (MPL-2.0). Built by native/build_plugin.py with NO_SERVER.

One local change, marked in the source: src/agent.c agent_release_turn, which frees the agent's TURN allocations
when it is destroyed (a Refresh with lifetime 0), so a relay does not hold their ports until they expire.
