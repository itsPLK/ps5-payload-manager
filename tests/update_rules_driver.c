/* Reads shared update-rule cases on stdin and prints the C answers.
 * Line format (tab-separated, "\N" = missing):
 *   C <a> <b> <last_update_a> <last_update_b>
 *   S <cat_version> <cat_last_update> <cat_checksum> <inst_version> <inst_last_update> <inst_checksum> */
#include <stdio.h>
#include <string.h>
#include "update_rules.h"

static const char *field(char **cursor) {
    char *start = *cursor, *tab = strchr(start, '\t');
    if (tab) { *tab = 0; *cursor = tab + 1; } else *cursor = start + strlen(start);
    return strcmp(start, "\\N") ? start : NULL;
}

int main(void) {
    static const char *names[] = {"installed", "update", "older"};
    char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        char *cursor = line + 2;
        if (line[0] == 'C') {
            const char *a = field(&cursor), *b = field(&cursor), *la = field(&cursor), *lb = field(&cursor);
            printf("%d\n", update_rules_compare(a, b, la, lb));
        } else {
            const char *v[6];
            for (int i = 0; i < 6; i++) v[i] = field(&cursor);
            printf("%s\n", names[update_rules_status(v[0], v[1], v[2], v[3], v[4], v[5])]);
        }
    }
    return 0;
}
