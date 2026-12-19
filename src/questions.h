#ifndef QUESTIONS_H
#define QUESTIONS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <limits.h>
#include <sys/types.h>
#include <sodium.h>

#define QUESTION_FILE "questions.txt"
// Chừa chỗ cho tên bản tin, các ID và thời hạn trong một dòng TCP 1024 byte.
#define QUESTION_FIELDS_SIZE 960

typedef struct
{
    unsigned int id;
    char answer;
    char fields[QUESTION_FIELDS_SIZE];
} Question;

typedef struct
{
    Question *items;
    size_t count;
    size_t next_index;
} QuestionBank;

static void clear_questions(QuestionBank *bank)
{
    free(bank->items);
    *bank = (QuestionBank){0};
}

static unsigned int parse_positive_id(const char *text)
{
    if (text[0] == '\0' || strspn(text, "0123456789") != strlen(text))
        return 0;
    errno = 0;
    unsigned long id = strtoul(text, NULL, 10);
    if (errno == ERANGE || id > UINT_MAX)
        return 0;
    return (unsigned int)id;
}

static int parse_question(char *line, Question *question)
{
    char *fields[7];
    for (int i = 0; i < 7; i++)
    {
        fields[i] = line;
        char *tab = strchr(line, '\t');
        if (i < 6)
        {
            if (tab == NULL)
                return 0;
            *tab = '\0';
            line = tab + 1;
        }
        else if (tab != NULL)
            return 0;

        if (fields[i][0] == '\0')
            return 0;
    }

    unsigned int id = parse_positive_id(fields[0]);
    if (id == 0)
        return 0;

    if (strlen(fields[6]) != 1 || strchr("ABCD", fields[6][0]) == NULL)
        return 0;

    int length = snprintf(question->fields, sizeof(question->fields),
                          "%s\t%s\t%s\t%s\t%s",
                          fields[1], fields[2], fields[3], fields[4], fields[5]);
    if (length < 0 || (size_t)length >= sizeof(question->fields))
        return 0;

    question->id = id;
    question->answer = fields[6][0];
    return 1;
}

static void shuffle_questions(QuestionBank *bank, unsigned int previous_id)
{
    for (size_t i = bank->count; i > 1; i--)
    {
        size_t j = randombytes_uniform((uint32_t)i);
        Question temp = bank->items[i - 1];
        bank->items[i - 1] = bank->items[j];
        bank->items[j] = temp;
    }

    if (bank->count > 1 && bank->items[0].id == previous_id)
    {
        size_t j = 1 + randombytes_uniform((uint32_t)(bank->count - 1));
        Question temp = bank->items[0];
        bank->items[0] = bank->items[j];
        bank->items[j] = temp;
    }
    bank->next_index = 0;
}

static int load_questions(QuestionBank *bank)
{
    FILE *file = fopen(QUESTION_FILE, "r");
    if (file == NULL)
    {
        perror(QUESTION_FILE);
        return 0;
    }

    QuestionBank loaded = {0};
    char *line = NULL;
    size_t line_capacity = 0;
    ssize_t length;
    int ok = 1;

    while ((length = getline(&line, &line_capacity, file)) >= 0)
    {
        if (memchr(line, '\0', (size_t)length) != NULL)
        {
            ok = 0;
            break;
        }
        while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            line[--length] = '\0';

        Question question;
        if (strchr(line, '\r') != NULL || !parse_question(line, &question))
        {
            ok = 0;
            break;
        }
        for (size_t i = 0; i < loaded.count; i++)
        {
            if (loaded.items[i].id == question.id)
            {
                ok = 0;
                break;
            }
        }
        if (!ok || loaded.count >= UINT32_MAX || loaded.count >= SIZE_MAX / sizeof(question))
        {
            ok = 0;
            break;
        }

        Question *items = realloc(loaded.items, (loaded.count + 1) * sizeof(question));
        if (items == NULL)
        {
            ok = 0;
            break;
        }
        loaded.items = items;
        loaded.items[loaded.count++] = question;
    }

    ok = ok && feof(file) && !ferror(file) && loaded.count > 0;
    free(line);
    fclose(file);
    if (!ok)
    {
        fprintf(stderr, "Không nạp được %s (dòng %zu).\n", QUESTION_FILE, loaded.count + 1);
        clear_questions(&loaded);
        return 0;
    }

    shuffle_questions(&loaded, 0);
    clear_questions(bank);
    *bank = loaded;
    return 1;
}

static const Question *next_question(QuestionBank *bank)
{
    if (bank->count == 0)
        return NULL;
    if (bank->next_index == bank->count)
        shuffle_questions(bank, bank->items[bank->count - 1].id);

    return &bank->items[bank->next_index++];
}

#endif /* QUESTIONS_H */
