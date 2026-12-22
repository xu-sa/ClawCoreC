#ifndef CLAW_CORE_TOOLKITS_BASH_H
#define CLAW_CORE_TOOLKITS_BASH_H

/* Permission levels for the bash toolkit (host controlled, NOT a tool argument). */
#define CLAW_BASH_PERM_DENY      0 /* all commands rejected */
#define CLAW_BASH_PERM_READONLY  1 /* read-only whitelist (ls/cat/grep/...) */
#define CLAW_BASH_PERM_WORKSPACE 2 /* read-only + write commands inside the work dir */

char toolkit_bash_register(void);
/* Change the process-wide permission level. Default: CLAW_BASH_PERM_WORKSPACE. */
void toolkit_bash_set_permission(int level);
int  toolkit_bash_get_permission(void);

#endif
