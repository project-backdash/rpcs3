# Rollback in one match

The match loop runs on the game's main emulated CPU thread (the owner PPU). RPCS3 calls
[`rollback_session::observe`](../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session.cpp)
at several instruction addresses per frame. [`boundary::run_steps`](../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_run.cpp)
handles one such call. A **tick** is one numbered step of the game. A correction runs the same tick again.

During a fight with three frames of prediction, suppose the remote input for tick 200 arrives at the start of 203. Ticks 200 through 202 have already run.

1. **Choose the inputs.** At a steady delay of two frames the local button word for 200 came from tick 198.
   [Input selection](../rpcs3/Emu/PBD/emulator/input/pbd_input_selection.cpp) samples the game's
   [pad ring](../rpcs3/Emu/PBD/emulator/input/pbd_input_ring.h) once per live tick and keeps the assigned word.
   For a missing remote word, [`remote_word`](../rpcs3/Emu/PBD/emulator/peer/pbd_input_readiness.cpp) repeats the
   last usable one, or zero if there is none. In lockstep, including character selection, the game waits instead.
2. **Save before waiting.** At [tick entry](../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_tick.cpp)
   the owner saves [its registers, fixed pages and session counters](../rpcs3/Emu/PBD/emulator/rollback/pbd_tick_checkpoint.cpp).
   [Write protection](../rpcs3/Emu/PBD/emulator/rollback/pbd_write_capture.cpp) captures old bytes of other
   eligible pages on a first write by the owner. Starting the next checkpoint closes the previous tick's list of writes.
   Nine slots leave room for the current checkpoint and up to eight earlier ticks.
3. **Check the prediction.** The [receiver](../rpcs3/Emu/PBD/emulator/peer/pbd_peer_receiver.cpp) queues
   [datagrams](../rpcs3/Emu/PBD/core/peer/pbd_peer_message.h). The owner
   [polls](../rpcs3/Emu/PBD/emulator/peer/pbd_peer_poll.cpp) and
   [looks for the earliest wrong prediction](../rpcs3/Emu/PBD/emulator/peer/pbd_peer_boundary_steps.cpp).
   If 200 matched and nothing else was wrong, play goes on without a restore. A throw break that read a later
   input early can make an earlier tick the first wrong one.
4. **Correct.** If 200 was the first wrong tick, [`restore_window`](../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_correction.cpp)
   selects its checkpoint. [Restore](../rpcs3/Emu/PBD/emulator/rollback/pbd_checkpoint_restore.cpp) applies the undo
   pages, fixed pages and owner registers in that order. The owner [resumes inside tick 200](../rpcs3/Emu/PBD/emulator/rollback/pbd_correction_execution.cpp)
   with its original frame clock and runs through 202 again. Each pass [writes the two words to register r3 in turn](../rpcs3/Emu/PBD/emulator/rollback/pbd_tick_input.cpp).
   The game computes the held and newly pressed buttons. Tick 203 takes a fresh checkpoint when the owner gets back to it.
5. **Publish only confirmed ticks.** The remote input for 201 may still be missing. Even after the correction,
   [completion](../rpcs3/Emu/PBD/emulator/rollback/pbd_boundary_completion.cpp) must leave predictions open to another
   correction. [Confirmed rows](../rpcs3/Emu/PBD/emulator/rollback/pbd_confirmed_rows.cpp) can go to a recording or a
   spectator. The peers [compare state hashes](../ARCHITECTURE.md#peer-contract) for the confirmed ticks they exchange.

Other threads, audio and the renderer keep running. A first write by another thread can hide a later owner write.
See [memory exclusions and shared pages](design/rollback-memory.md) and [known limits](../KNOWN-DEBT.md#safety-and-correctness).
The [correction test](../rpcs3/tests/pbd/correction_run_test.cpp) compares late and on-time input in a single-threaded
stand-in. It cannot detect a missing page in the real game.
