#include <sys/syscall.h>
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libqrtr.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "rmtfs.h"

#define RPROC_BASE_PATH		"/sys/bus/platform/drivers/qcom-q6v5-mss/"
#define RPROC_CLASS_PATH	"/sys/class/remoteproc/"
#define SUBSYS_MODEM_PATH	"/dev/subsys_modem"

#define QRTR_SVC_SERVREG_LOC	64
#define QRTR_SVC_TQFTP		4096

static pthread_t start_thread;
static pthread_t stop_thread;
static int rproc_state_fd = -1;
static int subsys_modem_fd = -1;
static bool use_subsys_pil = false;
static bool pil_started = false;
static pthread_mutex_t pil_lock = PTHREAD_MUTEX_INITIALIZER;
static int rproc_pipe[2];

static int rproc_init_by_modalias(void)
{
	struct dirent *rproc_de;
	char modalias[256];
	DIR *base_dir;
	int modalias_fd;
	int rproc_fd;
	int state_fd = -1;
	int base_fd;
	int ret;

	base_fd = open(RPROC_CLASS_PATH, O_RDONLY | O_DIRECTORY);
	if (base_fd < 0)
		return -1;

	base_dir = fdopendir(base_fd);
	if (!base_dir) {
		fprintf(stderr, "failed to open remoteproc class path\n");
		close(base_fd);
		return -1;
	}

	while (state_fd < 0 && (rproc_de = readdir(base_dir)) != NULL) {
		if (!strcmp(rproc_de->d_name, ".") ||
		    !strcmp(rproc_de->d_name, ".."))
			continue;

		rproc_fd = openat(base_fd, rproc_de->d_name, O_RDONLY | O_DIRECTORY);
		if (rproc_fd < 0)
			continue;

		modalias_fd = openat(rproc_fd, "device/modalias", O_RDONLY);
		if (modalias_fd < 0)
			goto close_rproc_fd;

		ret = read(modalias_fd, modalias, sizeof(modalias) - 1);
		if (ret < 0)
			goto close_modalias_fd;
		modalias[ret] = '\0';

		if (!strstr(modalias, "-mpss-pas") && !strstr(modalias, "-mss-pil"))
			goto close_modalias_fd;

		state_fd = openat(rproc_fd, "state", O_WRONLY);
		if (state_fd < 0) {
			fprintf(stderr,
				"unable to open remoteproc \"state\" control file of %s\n",
				rproc_de->d_name);
		}

close_modalias_fd:
		close(modalias_fd);
close_rproc_fd:
		close(rproc_fd);
	}
	closedir(base_dir);
	close(base_fd);

	return state_fd;
}

static int rproc_init_by_mss_driver(void)
{
	struct dirent *device_de;
	struct dirent *rproc_de;
	int rproc_base_fd;
	DIR *rproc_dir;
	DIR *base_dir;
	int device_fd;
	int rproc_fd;
	int state_fd = -1;
	int base_fd;

	base_fd = open(RPROC_BASE_PATH, O_RDONLY | O_DIRECTORY);
	if (base_fd < 0)
		return -1;

	base_dir = fdopendir(base_fd);
	if (!base_dir) {
		fprintf(stderr, "failed to open mss driver path\n");
		close(base_fd);
		return -1;
	}

	while (state_fd < 0 && (device_de = readdir(base_dir)) != NULL) {
		if (!strcmp(device_de->d_name, ".") ||
		    !strcmp(device_de->d_name, ".."))
			continue;

		device_fd = openat(base_fd, device_de->d_name, O_RDONLY | O_DIRECTORY);
		if (device_fd < 0)
			continue;

		rproc_base_fd = openat(device_fd, "remoteproc", O_RDONLY | O_DIRECTORY);
		if (rproc_base_fd < 0) {
			close(device_fd);
			continue;
		}

		rproc_dir = fdopendir(rproc_base_fd);
		while (state_fd < 0 && (rproc_de = readdir(rproc_dir)) != NULL) {
			if (!strcmp(rproc_de->d_name, ".") ||
			    !strcmp(rproc_de->d_name, ".."))
				continue;

			rproc_fd = openat(rproc_base_fd, rproc_de->d_name, O_RDONLY | O_DIRECTORY);
			if (rproc_fd < 0)
				continue;

			state_fd = openat(rproc_fd, "state", O_WRONLY);
			if (state_fd < 0) {
				fprintf(stderr,
					"unable to open remoteproc \"state\" control file of %s\n",
					device_de->d_name);
			}

			close(rproc_fd);
		}
		closedir(rproc_dir);
		close(rproc_base_fd);
		close(device_fd);
	}
	closedir(base_dir);
	close(base_fd);

	return state_fd;
}

/* Wait up to timeout_ms for pd-mapper and tqftpserv to appear on QRTR before booting modem. */
static void wait_for_qrtr_deps(unsigned int timeout_ms)
{
	struct sockaddr_qrtr sq;
	struct qrtr_packet pkt;
	struct timespec now, end;
	char buf[256];
	bool has_pd = false;
	bool has_tftp = false;
	socklen_t sl;
	int sock;

	sock = qrtr_open(0);
	if (sock < 0)
		return;

	if (qrtr_new_lookup(sock, QRTR_SVC_SERVREG_LOC, 0, 0) < 0 ||
	    qrtr_new_lookup(sock, QRTR_SVC_TQFTP, 0, 0) < 0) {
		qrtr_close(sock);
		return;
	}

	clock_gettime(CLOCK_MONOTONIC, &end);
	end.tv_sec += timeout_ms / 1000;
	end.tv_nsec += (timeout_ms % 1000) * 1000000L;
	if (end.tv_nsec >= 1000000000L) {
		end.tv_sec++;
		end.tv_nsec -= 1000000000L;
	}

	while (!has_pd || !has_tftp) {
		long rem_ms;
		ssize_t len;

		clock_gettime(CLOCK_MONOTONIC, &now);
		rem_ms = (end.tv_sec - now.tv_sec) * 1000L +
			 (end.tv_nsec - now.tv_nsec) / 1000000L;
		if (rem_ms <= 0)
			break;

		if (qrtr_poll(sock, (unsigned int)rem_ms) <= 0)
			break;

		sl = sizeof(sq);
		len = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&sq, &sl);
		if (len < 0) {
			if (errno == EINTR)
				continue;
			break;
		}

		if (qrtr_decode(&pkt, buf, (size_t)len, &sq) < 0)
			continue;

		if (pkt.type == QRTR_TYPE_NEW_SERVER) {
			if (pkt.service == QRTR_SVC_SERVREG_LOC)
				has_pd = true;
			else if (pkt.service == QRTR_SVC_TQFTP)
				has_tftp = true;
		}
	}

	fprintf(stderr, "[RMTFS] QRTR deps before modem boot: pd-mapper=%d tqftpserv=%d\n",
		has_pd, has_tftp);
	qrtr_close(sock);
}

int rproc_init(void)
{
	int state_fd;
	int ret;

	state_fd = rproc_init_by_modalias();
	if (state_fd < 0)
		state_fd = rproc_init_by_mss_driver();

	if (state_fd < 0) {
		if (access(SUBSYS_MODEM_PATH, R_OK) == 0) {
			use_subsys_pil = true;
		} else {
			return -1;
		}
	}

	ret = pipe(rproc_pipe);
	if (ret < 0) {
		if (state_fd >= 0)
			close(state_fd);
		return -1;
	}

	rproc_state_fd = state_fd;

	return rproc_pipe[0];
}

static void *do_rproc_start(void *unused __unused)
{
	ssize_t ret;

	if (use_subsys_pil) {
		pthread_mutex_lock(&pil_lock);
		if (pil_started) {
			pthread_mutex_unlock(&pil_lock);
			return NULL;
		}
		pil_started = true;
		pthread_mutex_unlock(&pil_lock);

		wait_for_qrtr_deps(5000);

		fprintf(stderr, "[RMTFS] booting modem via %s\n", SUBSYS_MODEM_PATH);
		int fd = open(SUBSYS_MODEM_PATH, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			fprintf(stderr, "[RMTFS] failed to open %s: %s\n",
				SUBSYS_MODEM_PATH, strerror(errno));
			pthread_mutex_lock(&pil_lock);
			pil_started = false;
			pthread_mutex_unlock(&pil_lock);
			return NULL;
		}

		pthread_mutex_lock(&pil_lock);
		subsys_modem_fd = fd;
		pthread_mutex_unlock(&pil_lock);
		fprintf(stderr, "[RMTFS] modem subsystem online\n");
		return NULL;
	}

	ret = pwrite(rproc_state_fd, "start", 5, 0);
	if (ret < 4) {
		fprintf(stderr, "failed to update start state: %s\n",
			strerror(errno));
	}

	return NULL;
}

int rproc_start(void)
{
	pthread_attr_t attr;

	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

	return pthread_create(&start_thread, &attr, do_rproc_start, NULL);
}

static void *do_rproc_stop(void *unused __unused)
{
	ssize_t ret;

	if (use_subsys_pil) {
		pthread_mutex_lock(&pil_lock);
		if (subsys_modem_fd >= 0) {
			close(subsys_modem_fd);
			subsys_modem_fd = -1;
		}
		pil_started = false;
		pthread_mutex_unlock(&pil_lock);
	} else if (rproc_state_fd >= 0) {
		ret = pwrite(rproc_state_fd, "stop", 4, 0);
		if (ret < 4) {
			fprintf(stderr, "failed to update stop state: %s\n",
				strerror(errno));
		}
	}

	ret = write(rproc_pipe[1], "Y", 1);
	if (ret != 1) {
		fprintf(stderr, "failed to signal event loop about exit\n");
		exit(0);
	}

	return NULL;
}

int rproc_stop(void)
{
	pthread_attr_t attr;

	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

	return pthread_create(&stop_thread, &attr, do_rproc_stop, NULL);
}
