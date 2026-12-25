# SPDX-License-Identifier: Apache-2.0

# Fails when no driver calls ieee802154_handle_ack(): the linker then drops it, and every frame
# with an ACK request would report NO_ACK.
execute_process(COMMAND ${NM} ${ELF} OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
if(NOT symbols MATCHES " T ieee802154_handle_ack\n")
  message(FATAL_ERROR "The 802.15.4 driver does not pass received ACKs to the stack")
endif()
