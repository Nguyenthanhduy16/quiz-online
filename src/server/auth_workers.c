#define _GNU_SOURCE
#include "quiz/auth_workers.h"
#include "quiz/frame.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { WORKER_COUNT = 2, WAITING_LIMIT = 32 };

typedef struct AuthNode {
    QuizAuthJob job;
    struct AuthNode *next;
} AuthNode;

typedef struct {
    AuthNode *head;
    AuthNode *tail;
} AuthQueue;

struct QuizAuthWorkers {
    int wake_pipe[2];
    pthread_t threads[WORKER_COUNT];
    size_t thread_count;
    pthread_mutex_t lock;
    pthread_cond_t work_available;
    AuthQueue waiting;
    AuthQueue completed;
    size_t waiting_count;
    size_t outstanding;
    bool stopping;
};

static void push(AuthQueue *queue, AuthNode *node)
{
    node->next = NULL;
    if (queue->tail != NULL) {
        queue->tail->next = node;
    } else {
        queue->head = node;
    }
    queue->tail = node;
}

static AuthNode *pop(AuthQueue *queue)
{
    AuthNode *node = queue->head;
    if (node != NULL) {
        queue->head = node->next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
    }
    return node;
}

static void free_node(AuthNode *node)
{
    quiz_wipe(&node->job, sizeof(node->job));
    free(node);
}

static QuizAuthResult hash_password(QuizAuthJob *job)
{
    QuizCredentials *credentials = &job->credentials;
    if (job->registering && RAND_bytes(credentials->salt, QUIZ_SALT_BYTES) != 1) {
        return QUIZ_AUTH_FAILED;
    }
    unsigned char derived[QUIZ_HASH_BYTES];
    QuizAuthResult result = QUIZ_AUTH_FAILED;
    if (PKCS5_PBKDF2_HMAC(job->password, (int)strlen(job->password), credentials->salt,
                         QUIZ_SALT_BYTES, credentials->iterations, EVP_sha256(),
                         QUIZ_HASH_BYTES, derived) == 1) {
        if (job->registering) {
            memcpy(credentials->hash, derived, sizeof(derived));
            result = QUIZ_AUTH_OK;
        } else {
            int mismatch = CRYPTO_memcmp(derived, credentials->hash, sizeof(derived));
            result = mismatch == 0 && credentials->user_id != 0 ? QUIZ_AUTH_OK : QUIZ_AUTH_REJECTED;
        }
    }
    quiz_wipe(derived, sizeof(derived));
    return result;
}

static void *run_worker(void *context)
{
    QuizAuthWorkers *workers = context;
    for (;;) {
        pthread_mutex_lock(&workers->lock);
        while (!workers->stopping && workers->waiting.head == NULL) {
            pthread_cond_wait(&workers->work_available, &workers->lock);
        }
        if (workers->stopping) {
            pthread_mutex_unlock(&workers->lock);
            return NULL;
        }
        AuthNode *node = pop(&workers->waiting);
        --workers->waiting_count;
        pthread_mutex_unlock(&workers->lock);

        node->job.result = hash_password(&node->job);
        quiz_wipe(node->job.password, sizeof(node->job.password));

        pthread_mutex_lock(&workers->lock);
        push(&workers->completed, node);
        pthread_mutex_unlock(&workers->lock);
        /* If the pipe fills, it is already readable. The queue holds every result. */
        while (write(workers->wake_pipe[1], "\0", 1) < 0 && errno == EINTR) {
        }
    }
}

QuizAuthWorkers *quiz_auth_workers_create(void)
{
    QuizAuthWorkers *workers = calloc(1, sizeof(*workers));
    if (workers == NULL) {
        return NULL;
    }
    int error = pthread_mutex_init(&workers->lock, NULL);
    if (error != 0) {
        free(workers);
        errno = error;
        return NULL;
    }
    error = pthread_cond_init(&workers->work_available, NULL);
    if (error != 0) {
        pthread_mutex_destroy(&workers->lock);
        free(workers);
        errno = error;
        return NULL;
    }
    if (pipe2(workers->wake_pipe, O_NONBLOCK | O_CLOEXEC) < 0) {
        error = errno;
        pthread_cond_destroy(&workers->work_available);
        pthread_mutex_destroy(&workers->lock);
        free(workers);
        errno = error;
        return NULL;
    }

    sigset_t signals, previous;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    error = pthread_sigmask(SIG_BLOCK, &signals, &previous);
    if (error == 0) {
        while (workers->thread_count < WORKER_COUNT) {
            error = pthread_create(&workers->threads[workers->thread_count], NULL, run_worker, workers);
            if (error != 0) {
                break;
            }
            ++workers->thread_count;
        }
        pthread_sigmask(SIG_SETMASK, &previous, NULL);
    }
    if (error != 0) {
        quiz_auth_workers_destroy(workers);
        errno = error;
        return NULL;
    }
    return workers;
}

void quiz_auth_workers_destroy(QuizAuthWorkers *workers)
{
    pthread_mutex_lock(&workers->lock);
    workers->stopping = true;
    pthread_cond_broadcast(&workers->work_available);
    pthread_mutex_unlock(&workers->lock);
    for (size_t i = 0; i < workers->thread_count; ++i) {
        pthread_join(workers->threads[i], NULL);
    }
    AuthNode *node;
    while ((node = pop(&workers->waiting)) != NULL) {
        free_node(node);
    }
    while ((node = pop(&workers->completed)) != NULL) {
        free_node(node);
    }
    close(workers->wake_pipe[0]);
    close(workers->wake_pipe[1]);
    pthread_cond_destroy(&workers->work_available);
    pthread_mutex_destroy(&workers->lock);
    free(workers);
}

int quiz_auth_workers_submit(QuizAuthWorkers *workers, const QuizAuthJob *job)
{
    pthread_mutex_lock(&workers->lock);
    if (workers->waiting_count == WAITING_LIMIT || workers->outstanding == WAITING_LIMIT + WORKER_COUNT) {
        pthread_mutex_unlock(&workers->lock);
        return EBUSY;
    }
    AuthNode *node = malloc(sizeof(*node));
    if (node == NULL) {
        pthread_mutex_unlock(&workers->lock);
        return ENOMEM;
    }
    node->job = *job;
    push(&workers->waiting, node);
    ++workers->waiting_count;
    ++workers->outstanding;
    pthread_cond_signal(&workers->work_available);
    pthread_mutex_unlock(&workers->lock);
    return 0;
}

int quiz_auth_workers_fd(const QuizAuthWorkers *workers)
{
    return workers->wake_pipe[0];
}

void quiz_auth_workers_drain(const QuizAuthWorkers *workers)
{
    char bytes[WAITING_LIMIT + WORKER_COUNT];
    ssize_t count;
    do {
        count = read(workers->wake_pipe[0], bytes, sizeof(bytes));
    } while (count > 0 || (count < 0 && errno == EINTR));
}

bool quiz_auth_workers_take(QuizAuthWorkers *workers, QuizAuthJob *job)
{
    pthread_mutex_lock(&workers->lock);
    AuthNode *node = pop(&workers->completed);
    if (node != NULL) {
        --workers->outstanding;
    }
    pthread_mutex_unlock(&workers->lock);
    if (node == NULL) {
        return false;
    }
    *job = node->job;
    free_node(node);
    return true;
}
