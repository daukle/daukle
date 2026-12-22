#include "greatest.h"

#include "migrate/proof.h"
#include "support.h"
#include "util/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

GREATEST_MAIN_DEFS();

#define PATH_SIZE 512
#define ZIP_SIZE 4096
#define DIFFERENCE_SIZE 512

static char root[PATH_SIZE];

static int write_file(const char *name, const char *bytes, size_t length) {
    char path[PATH_SIZE];
    snprintf(path, sizeof path, "%s/%s", root, name);
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 0;
    size_t written = fwrite(bytes, 1, length, file);
    fclose(file);
    return written == length;
}

static const int not_executable[] = { 0, 0, 0 };

static int write_zip(const char *name, const char *const *names, const char *const *contents,
                     size_t count) {
    char zip[ZIP_SIZE];
    size_t length = fr_test_zip_build(zip, sizeof zip, names, contents, not_executable, count, 0);
    return length > 0 && write_file(name, zip, length);
}

static int compare(fr_proof_kind kind, const char *old_name, const char *new_name, int *same,
                   char *difference, fr_error *err) {
    return fr_proof_compare(root, old_name, new_name, kind, same, difference, DIFFERENCE_SIZE, err);
}

TEST identical_bytes_are_the_same(void) {
    ASSERT(write_file("old.bin", "x", 1));
    ASSERT(write_file("new.bin", "x", 1));
    int same = 0;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_BYTES, "old.bin", "new.bin", &same, difference, &err));
    ASSERT(same);
    PASS();
}

TEST different_bytes_name_both_digests(void) {
    ASSERT(write_file("old.bin", "x", 1));
    ASSERT(write_file("new.bin", "y", 1));
    char old_digest[65];
    char new_digest[65];
    fr_sha256_hex("x", 1, old_digest);
    fr_sha256_hex("y", 1, new_digest);
    int same = 1;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_BYTES, "old.bin", "new.bin", &same, difference, &err));
    ASSERT(!same);
    ASSERT(strstr(difference, old_digest) != NULL);
    ASSERT(strstr(difference, new_digest) != NULL);
    PASS();
}

static int compare_texts(const char *old_text, size_t old_length, const char *new_text,
                         size_t new_length, char *difference) {
    if (!write_file("old.txt", old_text, old_length) || !write_file("new.txt", new_text, new_length)) {
        return 0;
    }
    int same = 1;
    fr_error err;
    if (compare(FR_PROOF_BYTES, "old.txt", "new.txt", &same, difference, &err) != FR_OK) return 0;
    return !same;
}

TEST bytes_proof_names_the_lines_only_on_each_side(void) {
    char difference[DIFFERENCE_SIZE] = "";
    ASSERT(compare_texts("a\nb\nc\n", 6, "a\nc\nd\n", 6, difference));
    ASSERT(strstr(difference, "only in the old build: \"b\"") != NULL);
    ASSERT(strstr(difference, "only in the new build: \"d\"") != NULL);
    ASSERT(strstr(difference, "\"a\"") == NULL);
    PASS();
}

TEST bytes_proof_counts_lines_past_the_first_five(void) {
    char difference[DIFFERENCE_SIZE] = "";
    const char *old_text = "l1\nl2\nl3\nl4\nl5\nl6\nl7\n";
    ASSERT(compare_texts(old_text, strlen(old_text), "", 0, difference));
    ASSERT(strstr(difference, "\"l5\"") != NULL);
    ASSERT(strstr(difference, "\"l6\"") == NULL);
    ASSERT(strstr(difference, "and 2 more") != NULL);
    PASS();
}

TEST bytes_proof_keeps_only_the_digests_for_binary_files(void) {
    char difference[DIFFERENCE_SIZE] = "";
    char old_digest[65];
    fr_sha256_hex("a\0b", 3, old_digest);
    ASSERT(compare_texts("a\0b", 3, "a\0c", 3, difference));
    ASSERT(strstr(difference, "only in") == NULL);
    ASSERT(strstr(difference, old_digest) != NULL);
    PASS();
}

TEST bytes_proof_reports_a_reordering(void) {
    char difference[DIFFERENCE_SIZE] = "";
    ASSERT(compare_texts("a\nb\n", 4, "b\na\n", 4, difference));
    ASSERT(strstr(difference, "the same lines in a different order") != NULL);
    PASS();
}

TEST bytes_proof_treats_crlf_as_different(void) {
    char difference[DIFFERENCE_SIZE] = "";
    ASSERT(compare_texts("a\r\n", 3, "a\n", 2, difference));
    ASSERT(strstr(difference, "only in the old build: \"a\\r\"") != NULL);
    ASSERT(strstr(difference, "only in the new build: \"a\"") != NULL);
    PASS();
}

TEST bytes_proof_names_a_final_newline_difference(void) {
    char difference[DIFFERENCE_SIZE] = "";
    ASSERT(compare_texts("a\nb", 3, "a\nb\n", 4, difference));
    ASSERT(strstr(difference, "only the final newline differs") != NULL);
    ASSERT(strstr(difference, "different order") == NULL);
    PASS();
}

static char *numbered_lines(size_t count, const char *prefix, size_t *out_length) {
    char *text = malloc(count * 24 + 1);
    size_t used = 0;
    for (size_t index = 0; text != NULL && index < count; index++) {
        used += (size_t) snprintf(text + used, 24, "%s%zu\n", prefix, (count * 7919u + index * 104729u) % 1000003u);
    }
    *out_length = used;
    return text;
}

TEST bytes_proof_stays_fast_on_a_large_text_file(void) {
    size_t old_length = 0;
    size_t new_length = 0;
    char *old_text = numbered_lines(200000, "old", &old_length);
    char *new_text = numbered_lines(200000, "new", &new_length);
    ASSERT(old_text != NULL && new_text != NULL);
    char difference[DIFFERENCE_SIZE] = "";
    clock_t started = clock();
    int differs = compare_texts(old_text, old_length, new_text, new_length, difference);
    double seconds = (double) (clock() - started) / CLOCKS_PER_SEC;
    free(old_text);
    free(new_text);
    ASSERT(differs);
    ASSERT(strstr(difference, "and 199995 more") != NULL);
    ASSERT(seconds < 5.0);
    PASS();
}

TEST archives_with_the_same_members_in_another_order_are_the_same(void) {
    const char *first_names[] = { "a.class", "b.class" };
    const char *first_contents[] = { "1", "2" };
    const char *second_names[] = { "b.class", "a.class" };
    const char *second_contents[] = { "2", "1" };
    ASSERT(write_zip("old.zip", first_names, first_contents, 2));
    ASSERT(write_zip("new.zip", second_names, second_contents, 2));
    int same = 0;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &same, difference, &err));
    ASSERT(same);
    PASS();
}

TEST an_archive_member_missing_on_one_side_is_named(void) {
    const char *both_names[] = { "a", "b" };
    const char *both_contents[] = { "1", "2" };
    const char *one_names[] = { "a" };
    const char *one_contents[] = { "1" };
    ASSERT(write_zip("old.zip", both_names, both_contents, 2));
    ASSERT(write_zip("new.zip", one_names, one_contents, 1));
    int same = 1;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &same, difference, &err));
    ASSERT(!same);
    ASSERT(strstr(difference, "\"b\"") != NULL);
    ASSERT(strstr(difference, "new") != NULL);
    PASS();
}

TEST an_archive_member_with_other_bytes_is_named(void) {
    const char *names[] = { "a" };
    const char *old_contents[] = { "1" };
    const char *new_contents[] = { "2" };
    ASSERT(write_zip("old.zip", names, old_contents, 1));
    ASSERT(write_zip("new.zip", names, new_contents, 1));
    int same = 1;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &same, difference, &err));
    ASSERT(!same);
    ASSERT(strstr(difference, "\"a\"") != NULL);
    PASS();
}

static int compares_json_member(fr_proof_kind kind, const char *old_text, const char *new_text,
                                const char *name, int *same) {
    const char *names[] = { name };
    const char *old_contents[] = { old_text };
    const char *new_contents[] = { new_text };
    if (!write_zip("old.zip", names, old_contents, 1) || !write_zip("new.zip", names, new_contents, 1)) return 0;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    return compare(kind, "old.zip", "new.zip", same, difference, &err) == FR_OK;
}

TEST archive_json_compares_a_json_member_by_its_value(void) {
    const char *old_text = "{\n  \"b\": [1, {\"y\": 2, \"x\": 1}],\n  \"a\": \"t\"\n}\n";
    const char *new_text = "{\"a\":\"t\",\"b\":[1,{\"x\":1,\"y\":2}]}";
    int same = 0;
    ASSERT(compares_json_member(FR_PROOF_ARCHIVE_JSON, old_text, new_text, "package/package.json", &same));
    ASSERT(same);
    ASSERT(compares_json_member(FR_PROOF_ARCHIVE, old_text, new_text, "package/package.json", &same));
    ASSERT(!same);
    PASS();
}

TEST archive_json_still_names_a_json_member_whose_value_differs(void) {
    int same = 1;
    ASSERT(compares_json_member(FR_PROOF_ARCHIVE_JSON, "{\"a\": [1, 2]}", "{\"a\": [2, 1]}", "x.json", &same));
    ASSERT(!same);
    PASS();
}

TEST archive_json_compares_other_members_by_their_bytes(void) {
    int same = 1;
    ASSERT(compares_json_member(FR_PROOF_ARCHIVE_JSON, "{\"a\": 1}", "{ \"a\": 1 }", "x.txt", &same));
    ASSERT(!same);
    ASSERT(compares_json_member(FR_PROOF_ARCHIVE_JSON, "{\"a\": 1", "{ \"a\": 1", "broken.json", &same));
    ASSERT(!same);
    PASS();
}

TEST a_missing_side_is_an_error(void) {
    ASSERT(write_file("new.bin", "x", 1));
    int same = 1;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_ERR, compare(FR_PROOF_BYTES, "absent.bin", "new.bin", &same, difference, &err));
    ASSERT(strstr(err.message, "absent.bin") != NULL);
    const char *names[] = { "a" };
    const char *contents[] = { "1" };
    ASSERT(write_zip("present.zip", names, contents, 1));
    ASSERT_EQ(FR_ERR, compare(FR_PROOF_ARCHIVE, "present.zip", "absent.zip", &same, difference, &err));
    ASSERT(strstr(err.message, "absent.zip") != NULL);
    PASS();
}

static size_t find_central_record(const unsigned char *bytes, size_t length) {
    static const unsigned char signature[4] = { 'P', 'K', 1, 2 };
    for (size_t offset = 0; offset + sizeof signature <= length; offset++) {
        if (memcmp(bytes + offset, signature, sizeof signature) == 0) return offset;
    }
    return length;
}

static void change_dos_field(unsigned char *field) {
    field[0] ^= 0xff;
    field[1] ^= 0x7f;
}

TEST archive_timestamps_are_ignored(void) {
    const char *names[] = { "a.class" };
    const char *contents[] = { "1" };
    char zip[ZIP_SIZE];
    size_t length = fr_test_zip_build(zip, sizeof zip, names, contents, not_executable, 1, 0);
    ASSERT(length > 0);
    ASSERT(write_file("old.zip", zip, length));

    unsigned char *bytes = (unsigned char *) zip;
    size_t central = find_central_record(bytes, length);
    ASSERT(central < length);
    change_dos_field(bytes + 10);
    change_dos_field(bytes + 12);
    change_dos_field(bytes + central + 12);
    change_dos_field(bytes + central + 14);
    ASSERT(write_file("new.zip", zip, length));

    int same = 0;
    char difference[DIFFERENCE_SIZE] = "";
    fr_error err;
    ASSERT_EQ(FR_OK, compare(FR_PROOF_BYTES, "old.zip", "new.zip", &same, difference, &err));
    ASSERT(!same);
    ASSERT_EQ(FR_OK, compare(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &same, difference, &err));
    ASSERT(same);
    PASS();
}

static int list_differences(fr_proof_kind kind, const char *old_name, const char *new_name,
                            fr_proof_differences *out) {
    fr_error err;
    return fr_proof_list_differences(root, old_name, new_name, kind, out, &err);
}

TEST every_archive_difference_is_listed_in_member_order(void) {
    const char *old_names[] = { "a.class", "b.class", "c.class" };
    const char *old_contents[] = { "1", "2", "3" };
    const char *new_names[] = { "d.class", "c.class", "a.class" };
    const char *new_contents[] = { "4", "3", "changed" };
    ASSERT(write_zip("old.zip", old_names, old_contents, 3));
    ASSERT(write_zip("new.zip", new_names, new_contents, 3));

    fr_proof_differences list = { 0 };
    ASSERT_EQ(FR_OK, list_differences(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &list));
    ASSERT_EQ(3u, list.count);
    ASSERT_STR_EQ("a.class", list.items[0].member);
    ASSERT_EQ(FR_PROOF_DIFFERENT_BYTES, list.items[0].kind);
    ASSERT_STR_EQ("b.class", list.items[1].member);
    ASSERT_EQ(FR_PROOF_ONLY_OLD, list.items[1].kind);
    ASSERT_STR_EQ("d.class", list.items[2].member);
    ASSERT_EQ(FR_PROOF_ONLY_NEW, list.items[2].kind);
    ASSERT(!list.truncated);
    fr_proof_differences_free(&list);
    PASS();
}

TEST equal_archives_list_no_difference(void) {
    const char *names[] = { "a.class", "b.class" };
    const char *contents[] = { "1", "2" };
    const char *reversed_names[] = { "b.class", "a.class" };
    const char *reversed_contents[] = { "2", "1" };
    ASSERT(write_zip("old.zip", names, contents, 2));
    ASSERT(write_zip("new.zip", reversed_names, reversed_contents, 2));
    fr_proof_differences list = { 0 };
    ASSERT_EQ(FR_OK, list_differences(FR_PROOF_ARCHIVE, "old.zip", "new.zip", &list));
    ASSERT_EQ(0u, list.count);
    fr_proof_differences_free(&list);
    PASS();
}

TEST different_bytes_list_one_difference_with_both_digests(void) {
    ASSERT(write_file("old.bin", "x", 1));
    ASSERT(write_file("new.bin", "y", 1));
    char old_digest[65];
    fr_sha256_hex("x", 1, old_digest);
    fr_proof_differences list = { 0 };
    ASSERT_EQ(FR_OK, list_differences(FR_PROOF_BYTES, "old.bin", "new.bin", &list));
    ASSERT_EQ(1u, list.count);
    ASSERT_EQ(NULL, list.items[0].member);
    ASSERT_EQ(FR_PROOF_DIFFERENT_BYTES, list.items[0].kind);
    ASSERT_STR_EQ(old_digest, list.old_digest);
    fr_proof_differences_free(&list);

    ASSERT(write_file("new.bin", "x", 1));
    ASSERT_EQ(FR_OK, list_differences(FR_PROOF_BYTES, "old.bin", "new.bin", &list));
    ASSERT_EQ(0u, list.count);
    fr_proof_differences_free(&list);
    PASS();
}

TEST the_difference_kinds_have_one_spelling_each(void) {
    ASSERT_STR_EQ("only-old", fr_proof_difference_kind_name(FR_PROOF_ONLY_OLD));
    ASSERT_STR_EQ("only-new", fr_proof_difference_kind_name(FR_PROOF_ONLY_NEW));
    ASSERT_STR_EQ("bytes", fr_proof_difference_kind_name(FR_PROOF_DIFFERENT_BYTES));
    ASSERT_STR_EQ("symlink-old", fr_proof_difference_kind_name(FR_PROOF_SYMLINK_OLD));
    ASSERT_STR_EQ("symlink-new", fr_proof_difference_kind_name(FR_PROOF_SYMLINK_NEW));
    PASS();
}

TEST the_kind_vocabulary_is_parsed_in_one_place(void) {
    fr_proof_kind kind;
    ASSERT_EQ(FR_OK, fr_proof_kind_parse("bytes", &kind));
    ASSERT_EQ(FR_PROOF_BYTES, kind);
    ASSERT_EQ(FR_OK, fr_proof_kind_parse("archive", &kind));
    ASSERT_EQ(FR_PROOF_ARCHIVE, kind);
    ASSERT_EQ(FR_OK, fr_proof_kind_parse("archive-json", &kind));
    ASSERT_EQ(FR_PROOF_ARCHIVE_JSON, kind);
    ASSERT_EQ(FR_ERR, fr_proof_kind_parse("Bytes", &kind));
    ASSERT_EQ(FR_ERR, fr_proof_kind_parse("", &kind));
    PASS();
}

SUITE(migrate_proof) {
    RUN_TEST(identical_bytes_are_the_same);
    RUN_TEST(different_bytes_name_both_digests);
    RUN_TEST(bytes_proof_names_the_lines_only_on_each_side);
    RUN_TEST(bytes_proof_counts_lines_past_the_first_five);
    RUN_TEST(bytes_proof_keeps_only_the_digests_for_binary_files);
    RUN_TEST(bytes_proof_reports_a_reordering);
    RUN_TEST(bytes_proof_treats_crlf_as_different);
    RUN_TEST(bytes_proof_names_a_final_newline_difference);
    RUN_TEST(bytes_proof_stays_fast_on_a_large_text_file);
    RUN_TEST(archives_with_the_same_members_in_another_order_are_the_same);
    RUN_TEST(an_archive_member_missing_on_one_side_is_named);
    RUN_TEST(an_archive_member_with_other_bytes_is_named);
    RUN_TEST(archive_json_compares_a_json_member_by_its_value);
    RUN_TEST(archive_json_still_names_a_json_member_whose_value_differs);
    RUN_TEST(archive_json_compares_other_members_by_their_bytes);
    RUN_TEST(a_missing_side_is_an_error);
    RUN_TEST(archive_timestamps_are_ignored);
    RUN_TEST(the_kind_vocabulary_is_parsed_in_one_place);
    RUN_TEST(every_archive_difference_is_listed_in_member_order);
    RUN_TEST(equal_archives_list_no_difference);
    RUN_TEST(different_bytes_list_one_difference_with_both_digests);
    RUN_TEST(the_difference_kinds_have_one_spelling_each);
}

int main(int argc, char **argv) {
    snprintf(root, sizeof root, "%s/proof-%d", fr_test_temp_base(), fr_test_process_id());
    fr_test_remove_tree(root);
    fr_test_make_directory(root);
    GREATEST_MAIN_BEGIN();
    RUN_SUITE(migrate_proof);
    fr_test_remove_tree(root);
    GREATEST_MAIN_END();
}
