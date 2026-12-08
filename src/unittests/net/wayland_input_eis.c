// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Test compositor for the portal's ConnectToEIS socket. Input is synthetic.
#include <libeis.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
  struct eis *ctx = eis_new(NULL);
  if (argc != 2 || eis_setup_backend_socket(ctx, argv[1]) != 0)
    return 1;
  puts("ready");
  fflush(stdout);
  struct pollfd fds[] = {{eis_get_fd(ctx), POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
  struct eis_device *device = NULL;
  const enum eis_device_capability caps[] = {
      EIS_DEVICE_CAP_POINTER, EIS_DEVICE_CAP_BUTTON, EIS_DEVICE_CAP_SCROLL, EIS_DEVICE_CAP_KEYBOARD
  };
  for (;;) {
    if (poll(fds, 2, 10000) <= 0)
      return 2;
    eis_dispatch(ctx);
    struct eis_event *event;
    while ((event = eis_get_event(ctx))) {
      struct eis_client *client = eis_event_get_client(event);
      struct eis_seat *seat;
      switch (eis_event_get_type(event)) {
      case EIS_EVENT_CLIENT_CONNECT:
        if (eis_client_is_sender(client))
          return 3;
        eis_client_connect(client);
        seat = eis_client_new_seat(client, "test seat");
        for (size_t i = 0; i < 4; ++i)
          eis_seat_configure_capability(seat, caps[i]);
        eis_seat_add(seat);
        eis_seat_unref(seat);
        break;
      case EIS_EVENT_CLIENT_DISCONNECT:
        device = eis_device_unref(device);
        puts("disconnected");
        fflush(stdout);
        break;
      case EIS_EVENT_SEAT_BIND:
        if (device)
          break;
        seat = eis_event_get_seat(event);
        device = eis_seat_new_device(seat);
        eis_device_configure_type(device, EIS_DEVICE_TYPE_VIRTUAL);
        eis_device_configure_name(device, "test input");
        for (size_t i = 0; i < 4; ++i)
          eis_device_configure_capability(device, caps[i]);
        eis_device_add(device);
        eis_device_resume(device);
        puts("bound");
        fflush(stdout);
        break;
      default:
        break;
      }
      eis_event_unref(event);
    }
    if ((fds[1].revents & POLLIN) && device) {
      char command;
      if (read(STDIN_FILENO, &command, 1) != 1)
        return 0;
      eis_device_start_emulating(device, 1);
      eis_device_pointer_motion(device, 17, -9);
      eis_device_button_button(device, BTN_LEFT, true);
      eis_device_keyboard_key(device, KEY_A, true);
      eis_device_frame(device, eis_now(ctx));
      if (command == 'H')
        continue;
      eis_device_button_button(device, BTN_LEFT, false);
      eis_device_keyboard_key(device, KEY_A, false);
      eis_device_scroll_discrete(device, 0, 120);
      eis_device_frame(device, eis_now(ctx));
      eis_device_stop_emulating(device);
    }
  }
}
