#ifndef SHELL_UI_H
#define SHELL_UI_H

/* Returns 1 when the PS5 web browser has a page open (SceNKWebProcess). */
int ps5_browser_running(void);

/* Navigates to the PS5 home screen, as if the PS button had been pressed.
 * The system closes the web browser on the way. Returns 0 on success. */
int ps5_return_to_home(void);

#endif
