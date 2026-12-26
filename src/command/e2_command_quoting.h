/* ANSI-C quoted literals in the internal command interpreter. */
#ifndef __E2_COMMAND_QUOTING_H__
#define __E2_COMMAND_QUOTING_H__
#include <glib.h>

typedef struct _E2_CommandQuotes E2_CommandQuotes;
typedef enum
{
	E2_COMMAND_QUOTE_ORIGINAL, /* restore UTF-8 source for logs and nested commands */
	E2_COMMAND_QUOTE_PLAIN,    /* UTF-8 in double quotes, for arguments of actions */
	E2_COMMAND_QUOTE_SHELL,    /* native bytes, safely quoted for a shell */
	E2_COMMAND_QUOTE_ARGUMENT  /* native bytes in an already parsed argument */
} E2_CommandQuoteMode;

/* Replace top-level $'...' literals with quoted placeholders while expanding
 * macros, variables and wildcards. Can append literals to an existing context. */
gchar *e2_command_quotes_protect (const gchar *text, E2_CommandQuotes **quotes,
	GError **error);
gchar *e2_command_quotes_restore (E2_CommandQuotes *quotes, const gchar *text,
	E2_CommandQuoteMode mode);
void e2_command_quotes_free (E2_CommandQuotes *quotes);

/* Get the quote character which is still open at the end of text, '$' for a
 * $'...' literal, or '\0'. */
gchar e2_command_open_quote (const gchar *text);
/* Quote the UTF-8 name or path of an item for use in a command, so that it's one
 * argument in which nothing is taken as a macro, a variable or shell syntax.
 * context is the quote character which is open where the result will be put. */
gchar *e2_command_quote_name (const gchar *name, gchar context);
/* Get the UTF-8 content of a possibly quoted word of a command. A quote which is
 * open at the end is accepted. */
gchar *e2_command_unquote_word (const gchar *word);
/* Get the UTF-8 command, with any names quoted by the function above, as native
 * text for a shell which may not know $'...' literals. Or NULL if one is invalid. */
gchar *e2_command_get_shell_text (const gchar *command);
/* Get the macro, if command only changes the directory to an unquoted name or
 * path e.g. "cd %%f", or else NULL. */
const gchar *e2_command_get_cd_macro (const gchar *command);
#endif
