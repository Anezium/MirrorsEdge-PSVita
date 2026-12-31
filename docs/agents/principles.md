# Engineering principles

Release a mapped GPU block through its recorded mapping before freeing its UID.
Three retained USSE blocks cost 212,992 bytes per renderer and eventually prevented SP05 from starting.
Enforced by `render_lifetime` and `gate.py endurance`.

Verify clock transitions by readback, including the first transition after another title.
A GPU inherited at 222 MHz could read 222 while rendering slowly.
Enforced by `test_scene_clocks.cpp` and `gate.py endurance`.

Exercise chapter changes in one process and require live play followed by a clean return.
RC3 could reopen the title after refusing SP05 without producing a crash dump.
Enforced by `gate.py merge` with the full hardware log.

Bind a console result to the tested executable and cook.
A successful diagnostic build used different code and data from the release candidate.
Enforced by the build receipt, VPK comparison and `gate.py endurance`.

Keep the owner's profile outside automated menu sessions.
Chapter selection and tutorial progress can write the active profile during endurance testing.
Enforced by `test_save.flag` and the logged save folder in `gate.py endurance`.
