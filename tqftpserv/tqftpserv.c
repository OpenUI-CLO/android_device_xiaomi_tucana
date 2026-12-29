/*
 * Copyright (c) 2018, Linaro Ltd.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 * this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors
 * may be used to endorse or promote products derived from this software without
 * specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
#include <arpa/inet.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <libqrtr.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "list.h"
#include "translate.h"

#define MAX(x, y) ((x) > (y) ? (x) : (y))
#define MAX_BLKSIZE 65464
#define MAX_WSIZE 4

enum {
	OP_RRQ = 1,
	OP_WRQ,
	OP_DATA,
	OP_ACK,
	OP_ERROR,
	OP_OACK,
};

struct tftp_client {
	struct list_head node;

	struct sockaddr_qrtr sq;

	int sock;
	int fd;

	size_t blksize;
	size_t rsize;
	size_t wsize;
	unsigned int timeoutms;
	off_t seek_offset;
	off_t transfer_len;
	uint16_t last_block;
	bool eof_sent;
};

static struct list_head readers = LIST_INIT(readers);
static struct list_head writers = LIST_INIT(writers);

static ssize_t qrtr_send_retry(int sock, const void *buf, size_t len)
{
	ssize_t ret;
	int tries;

	for (tries = 0; tries < 50; tries++) {
		ret = send(sock, buf, len, 0);
		if (ret >= 0)
			return ret;
		if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOBUFS && errno != EINTR)
			return -errno;
		usleep(2000);
	}
	return -EAGAIN;
}

static ssize_t tftp_send_data(struct tftp_client *client,
			      unsigned int block, size_t rel_offset)
{
	ssize_t len;
	size_t to_read;
	char *buf;
	char *p;

	if (client->eof_sent)
		return 0;

	if ((off_t)rel_offset > client->transfer_len)
		return 0;

	to_read = client->blksize;
	if ((off_t)rel_offset + (off_t)to_read > client->transfer_len)
		to_read = (size_t)(client->transfer_len - (off_t)rel_offset);

	buf = malloc(4 + client->blksize);
	if (!buf)
		return -ENOMEM;
	p = buf;

	*p++ = 0;
	*p++ = OP_DATA;

	*p++ = (block >> 8) & 0xff;
	*p++ = block & 0xff;

	if (to_read == 0) {
		client->eof_sent = true;
		client->last_block = (uint16_t)block;
		len = qrtr_send_retry(client->sock, buf, 4);
		free(buf);
		return len;
	}

	len = pread(client->fd, p, to_read, client->seek_offset + (off_t)rel_offset);
	if (len < 0) {
		fprintf(stderr, "[TQFTP] failed to read data: %s\n", strerror(errno));
		free(buf);
		return -errno;
	}

	if ((size_t)len < client->blksize) {
		client->eof_sent = true;
		client->last_block = (uint16_t)block;
	}

	p += len;
	len = qrtr_send_retry(client->sock, buf, (size_t)(p - buf));
	free(buf);

	return len;
}

static int tftp_send_ack(int sock, int block)
{
	struct {
		uint16_t opcode;
		uint16_t block;
	} ack = { htons(OP_ACK), htons(block) };

	return (int)qrtr_send_retry(sock, &ack, sizeof(ack));
}

static int tftp_send_oack(int sock, size_t *blocksize, ssize_t *tsize,
			  size_t *wsize, unsigned int *timeoutms, size_t *rsize,
			  off_t *seek_offset)
{
	char buf[512];
	char *p = buf;
	int n;

	*p++ = 0;
	*p++ = OP_OACK;

	if (blocksize) {
		strcpy(p, "blksize");
		p += 8;

		n = sprintf(p, "%zu", *blocksize);
		p += n;
		*p++ = '\0';
	}

	if (timeoutms) {
		strcpy(p, "timeoutms");
		p += 10;

		n = sprintf(p, "%u", *timeoutms);
		p += n;
		*p++ = '\0';
	}

	if (tsize && *tsize >= 0) {
		strcpy(p, "tsize");
		p += 6;

		n = sprintf(p, "%zd", *tsize);
		p += n;
		*p++ = '\0';
	}

	if (wsize) {
		strcpy(p, "wsize");
		p += 6;

		n = sprintf(p, "%zu", *wsize);
		p += n;
		*p++ = '\0';
	}

	if (rsize) {
		strcpy(p, "rsize");
		p += 6;

		n = sprintf(p, "%zu", *rsize);
		p += n;
		*p++ = '\0';
	}

	if (seek_offset) {
		strcpy(p, "seek");
		p += 5;

		n = sprintf(p, "%lld", (long long)*seek_offset);
		p += n;
		*p++ = '\0';
	}

	return (int)qrtr_send_retry(sock, buf, (size_t)(p - buf));
}

static int tftp_send_error(int sock, int code, const char *msg)
{
	size_t len;
	char *buf;
	int rc;

	len = 4 + strlen(msg) + 1;

	buf = calloc(1, len);
	if (!buf)
		return -1;

	*(uint16_t *)buf = htons(OP_ERROR);
	*(uint16_t *)(buf + 2) = htons(code);
	strcpy(buf + 4, msg);

	rc = (int)qrtr_send_retry(sock, buf, len);
	free(buf);
	return rc;
}

static void parse_options(const char *p, const char *end,
			  size_t *blksize, bool *has_blksize,
			  unsigned int *timeoutms, bool *has_timeoutms,
			  ssize_t *tsize, bool *has_tsize,
			  size_t *rsize, bool *has_rsize,
			  size_t *wsize, bool *has_wsize,
			  off_t *seek_offset, bool *has_seek)
{
	while (p < end) {
		const char *opt = p;
		size_t olen = strnlen(opt, (size_t)(end - p));
		p += olen + 1;
		if (p >= end)
			break;

		const char *value = p;
		size_t vlen = strnlen(value, (size_t)(end - p));
		p += vlen + 1;

		if (!strcasecmp(opt, "blksize")) {
			size_t v = (size_t)atoi(value);
			if (v >= 8 && v <= MAX_BLKSIZE) {
				*blksize = v;
				*has_blksize = true;
			}
		} else if (!strcasecmp(opt, "timeoutms")) {
			*timeoutms = (unsigned int)atoi(value);
			*has_timeoutms = true;
		} else if (!strcasecmp(opt, "timeout")) {
			*timeoutms = (unsigned int)atoi(value) * 1000;
			*has_timeoutms = true;
		} else if (!strcasecmp(opt, "tsize")) {
			*tsize = (ssize_t)atoll(value);
			*has_tsize = true;
		} else if (!strcasecmp(opt, "rsize")) {
			*rsize = (size_t)atoll(value);
			*has_rsize = true;
		} else if (!strcasecmp(opt, "wsize")) {
			size_t v = (size_t)atoi(value);
			if (v >= 1) {
				if (v > MAX_WSIZE)
					v = MAX_WSIZE;
				*wsize = v;
				*has_wsize = true;
			}
		} else if (!strcasecmp(opt, "seek")) {
			off_t v = (off_t)atoll(value);
			if (v >= 0) {
				*seek_offset = v;
				*has_seek = true;
			}
		} else {
			fprintf(stderr, "[TQFTP] Ignoring unknown option '%s'='%s'\n", opt, value);
		}
	}
}

static void handle_rrq(const char *buf, size_t len, struct sockaddr_qrtr *sq)
{
	struct tftp_client *client;
	const char *filename;
	const char *mode;
	const char *end = buf + len;
	const char *p;
	struct stat sb;
	ssize_t tsize = -1;
	size_t blksize = 512;
	unsigned int timeoutms = 1000;
	size_t rsize = 0;
	size_t wsize = 1;
	off_t seek_offset = 0;
	off_t avail;
	bool has_blksize = false, has_timeoutms = false, has_tsize = false;
	bool has_rsize = false, has_wsize = false, has_seek = false;
	bool do_oack = false;
	int sock;
	int ret;
	int fd;

	p = buf + 2;
	filename = p;
	p += strnlen(filename, (size_t)(end - p)) + 1;
	if (p >= end)
		return;

	mode = p;
	p += strnlen(mode, (size_t)(end - p)) + 1;

	if (strcasecmp(mode, "octet")) {
		fprintf(stderr, "[TQFTP] not octet, reject\n");
		return;
	}

	if (p < end) {
		do_oack = true;
		parse_options(p, end,
			      &blksize, &has_blksize,
			      &timeoutms, &has_timeoutms,
			      &tsize, &has_tsize,
			      &rsize, &has_rsize,
			      &wsize, &has_wsize,
			      &seek_offset, &has_seek);
	}

	sock = qrtr_open(0);
	if (sock < 0) {
		fprintf(stderr, "[TQFTP] unable to create new qrtr socket, reject\n");
		return;
	}

	ret = connect(sock, (struct sockaddr *)sq, sizeof(*sq));
	if (ret < 0) {
		fprintf(stderr, "[TQFTP] unable to connect new qrtr socket to remote\n");
		close(sock);
		return;
	}

	fd = translate_open(filename, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "[TQFTP] RRQ %s: open failed (%d: %s)\n",
			filename, errno, strerror(errno));
		tftp_send_error(sock, 1, "file not found");
		close(sock);
		return;
	}

	if (fstat(fd, &sb) < 0)
		sb.st_size = 0;

	if (seek_offset > sb.st_size)
		seek_offset = sb.st_size;
	avail = sb.st_size - seek_offset;

	if (has_rsize) {
		if (rsize == 0 || (off_t)rsize > avail)
			rsize = (size_t)avail;
		avail = (off_t)rsize;
	}

	if (has_tsize)
		tsize = avail;

	fprintf(stderr, "[TQFTP] RRQ %s (size=%lld seek=%lld rsize=%zu blksize=%zu wsize=%zu)\n",
		filename, (long long)sb.st_size, (long long)seek_offset,
		has_rsize ? rsize : 0, blksize, wsize);

	client = calloc(1, sizeof(*client));
	if (!client) {
		close(fd);
		close(sock);
		return;
	}
	client->sq = *sq;
	client->sock = sock;
	client->fd = fd;
	client->blksize = blksize;
	client->rsize = rsize;
	client->wsize = wsize;
	client->timeoutms = timeoutms;
	client->seek_offset = seek_offset;
	client->transfer_len = avail;

	list_add(&readers, &client->node);

	if (do_oack) {
		tftp_send_oack(client->sock,
			       has_blksize ? &blksize : NULL,
			       has_tsize ? &tsize : NULL,
			       has_wsize ? &wsize : NULL,
			       has_timeoutms ? &client->timeoutms : NULL,
			       has_rsize ? &rsize : NULL,
			       has_seek ? &seek_offset : NULL);
	} else {
		tftp_send_data(client, 1, 0);
	}
}

static void handle_wrq(const char *buf, size_t len, struct sockaddr_qrtr *sq)
{
	struct tftp_client *client;
	const char *filename;
	const char *mode;
	const char *end = buf + len;
	const char *p;
	ssize_t tsize = -1;
	size_t blksize = 512;
	unsigned int timeoutms = 1000;
	size_t rsize = 0;
	size_t wsize = 1;
	off_t seek_offset = 0;
	bool has_blksize = false, has_timeoutms = false, has_tsize = false;
	bool has_rsize = false, has_wsize = false, has_seek = false;
	bool do_oack = false;
	int sock;
	int ret;
	int fd;

	p = buf + 2;
	filename = p;
	p += strnlen(filename, (size_t)(end - p)) + 1;
	if (p >= end)
		return;

	mode = p;
	p += strnlen(mode, (size_t)(end - p)) + 1;

	if (strcasecmp(mode, "octet")) {
		fprintf(stderr, "[TQFTP] not octet, reject\n");
		return;
	}

	if (p < end) {
		do_oack = true;
		parse_options(p, end,
			      &blksize, &has_blksize,
			      &timeoutms, &has_timeoutms,
			      &tsize, &has_tsize,
			      &rsize, &has_rsize,
			      &wsize, &has_wsize,
			      &seek_offset, &has_seek);
	}

	sock = qrtr_open(0);
	if (sock < 0) {
		fprintf(stderr, "[TQFTP] unable to create new qrtr socket, reject\n");
		return;
	}

	ret = connect(sock, (struct sockaddr *)sq, sizeof(*sq));
	if (ret < 0) {
		fprintf(stderr, "[TQFTP] unable to connect new qrtr socket to remote\n");
		close(sock);
		return;
	}

	/* A write with an offset updates part of the file: keep the rest */
	fd = translate_open(filename, O_WRONLY | O_CREAT |
			    (seek_offset > 0 ? 0 : O_TRUNC));
	if (fd < 0) {
		fprintf(stderr, "[TQFTP] WRQ %s: open failed (%d: %s)\n",
			filename, errno, strerror(errno));
		tftp_send_error(sock, 2, "access violation");
		close(sock);
		return;
	}

	if (has_seek && seek_offset > 0)
		lseek(fd, seek_offset, SEEK_SET);

	fprintf(stderr, "[TQFTP] WRQ %s (seek=%lld blksize=%zu wsize=%zu)\n",
		filename, (long long)seek_offset, blksize, wsize);

	client = calloc(1, sizeof(*client));
	if (!client) {
		close(fd);
		close(sock);
		return;
	}
	client->sq = *sq;
	client->sock = sock;
	client->fd = fd;
	client->blksize = blksize;
	client->rsize = rsize;
	client->wsize = wsize;
	client->timeoutms = timeoutms;
	client->seek_offset = seek_offset;

	if (do_oack) {
		ret = tftp_send_oack(client->sock,
				     has_blksize ? &blksize : NULL,
				     has_tsize ? &tsize : NULL,
				     has_wsize ? &wsize : NULL,
				     has_timeoutms ? &client->timeoutms : NULL,
				     has_rsize ? &rsize : NULL,
				     has_seek ? &seek_offset : NULL);
	} else {
		ret = tftp_send_ack(client->sock, 0);
	}
	if (ret < 0) {
		fprintf(stderr, "[TQFTP] unable to send wrq response\n");
		close(sock);
		close(fd);
		free(client);
		return;
	}

	list_add(&writers, &client->node);
}

static int handle_reader(struct tftp_client *client)
{
	struct sockaddr_qrtr sq;
	unsigned int block;
	uint16_t last;
	char buf[128];
	socklen_t sl;
	ssize_t len;
	ssize_t n = 0;
	int opcode;
	int ret;

	sl = sizeof(sq);
	len = recvfrom(client->sock, buf, sizeof(buf) - 1, 0, (void *)&sq, &sl);
	if (len < 0) {
		ret = -errno;
		if (ret != -ENETRESET)
			fprintf(stderr, "[TQFTP] recvfrom failed: %d\n", ret);
		return -1;
	}

	if (sq.sq_node != client->sq.sq_node ||
	    sq.sq_port != client->sq.sq_port) {
		fprintf(stderr, "[TQFTP] Discarding spoofed message\n");
		return -1;
	}

	if (len < 4)
		return -1;

	opcode = ((unsigned char)buf[0] << 8) | (unsigned char)buf[1];
	if (opcode == OP_ERROR) {
		buf[len] = '\0';
		fprintf(stderr, "[TQFTP] Remote returned an error: %s\n", buf + 4);
		return -1;
	} else if (opcode != OP_ACK) {
		fprintf(stderr, "[TQFTP] Expected ACK, got %d\n", opcode);
		return -1;
	}

	last = ((unsigned char)buf[2] << 8) | (unsigned char)buf[3];
	if (client->eof_sent && last == client->last_block)
		return 0;

	for (block = last; block < last + client->wsize; block++) {
		n = tftp_send_data(client, block + 1,
				   (size_t)block * client->blksize);
		if (n < 0) {
			fprintf(stderr, "[TQFTP] Sent block %u failed: %zd\n", block + 1, n);
			return -1;
		}
		if (n == 0 || client->eof_sent)
			break;
	}

	return 1;
}

static int write_all(int fd, const char *buf, size_t len)
{
	ssize_t n;

	while (len > 0) {
		n = write(fd, buf, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		buf += n;
		len -= (size_t)n;
	}
	return 0;
}

static int handle_writer(struct tftp_client *client)
{
	struct sockaddr_qrtr sq;
	uint16_t block;
	size_t payload;
	size_t bufsz = 4 + client->blksize;
	char *buf;
	socklen_t sl;
	ssize_t len;
	int opcode;
	int ret;

	buf = malloc(bufsz);
	if (!buf)
		return -1;

	sl = sizeof(sq);
	len = recvfrom(client->sock, buf, bufsz, 0, (void *)&sq, &sl);
	if (len < 0) {
		ret = -errno;
		if (ret != -ENETRESET)
			fprintf(stderr, "[TQFTP] recvfrom failed: %d\n", ret);
		free(buf);
		return -1;
	}

	if (sq.sq_node != client->sq.sq_node ||
	    sq.sq_port != client->sq.sq_port) {
		free(buf);
		return -1;
	}

	if (len < 4) {
		free(buf);
		return -1;
	}

	opcode = ((unsigned char)buf[0] << 8) | (unsigned char)buf[1];
	block = ((unsigned char)buf[2] << 8) | (unsigned char)buf[3];
	if (opcode != OP_DATA) {
		fprintf(stderr, "[TQFTP] Expected DATA opcode, got %d\n", opcode);
		tftp_send_error(client->sock, 4, "Expected DATA opcode");
		free(buf);
		return -1;
	}

	payload = (size_t)len - 4;
	if (write_all(client->fd, buf + 4, payload) < 0) {
		fprintf(stderr, "[TQFTP] failed to write data: %s\n", strerror(errno));
		tftp_send_error(client->sock, 3, "write failed");
		free(buf);
		return -1;
	}

	free(buf);
	tftp_send_ack(client->sock, block);

	if (payload < client->blksize) {
		fsync(client->fd);
		return 0;
	}
	return 1;
}

static void client_close_and_free(struct tftp_client *client)
{
	list_del(&client->node);
	close(client->sock);
	close(client->fd);
	free(client);
}

static int run_tqftpserv(void)
{
	struct tftp_client *client;
	struct tftp_client *next;
	struct sockaddr_qrtr sq;
	struct qrtr_packet pkt;
	socklen_t sl;
	ssize_t len;
	char buf[4096];
	fd_set rfds;
	int nfds;
	int opcode;
	int ret = 0;
	int fd;

	fd = qrtr_open(0);
	if (fd < 0) {
		fprintf(stderr, "[TQFTP] failed to open qrtr socket\n");
		return -1;
	}

	ret = qrtr_publish(fd, 4096, 1, 0);
	if (ret < 0) {
		fprintf(stderr, "[TQFTP] failed to publish tqftp service\n");
		close(fd);
		return ret;
	}

	for (;;) {
		FD_ZERO(&rfds);
		FD_SET(fd, &rfds);
		nfds = fd;

		list_for_each_entry(client, &writers, node) {
			FD_SET(client->sock, &rfds);
			nfds = MAX(nfds, client->sock);
		}

		list_for_each_entry(client, &readers, node) {
			FD_SET(client->sock, &rfds);
			nfds = MAX(nfds, client->sock);
		}

		ret = select(nfds + 1, &rfds, NULL, NULL, NULL);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "[TQFTP] select failed: %s\n", strerror(errno));
			break;
		}

		list_for_each_entry_safe(client, next, &writers, node) {
			if (FD_ISSET(client->sock, &rfds)) {
				ret = handle_writer(client);
				if (ret <= 0)
					client_close_and_free(client);
			}
		}

		list_for_each_entry_safe(client, next, &readers, node) {
			if (FD_ISSET(client->sock, &rfds)) {
				ret = handle_reader(client);
				if (ret <= 0)
					client_close_and_free(client);
			}
		}

		if (FD_ISSET(fd, &rfds)) {
			sl = sizeof(sq);
			len = recvfrom(fd, buf, sizeof(buf), 0, (void *)&sq, &sl);
			if (len < 0) {
				ret = -errno;
				if (ret != -ENETRESET)
					fprintf(stderr, "[TQFTP] recvfrom failed: %d\n", ret);
				break;
			}

			if (sq.sq_port == QRTR_PORT_CTRL) {
				ret = qrtr_decode(&pkt, buf, (size_t)len, &sq);
				if (ret < 0) {
					fprintf(stderr, "[TQFTP] unable to decode qrtr packet\n");
					break;
				}

				/* These come from the name service: the peer is in the packet */
				switch (pkt.type) {
				case QRTR_TYPE_BYE:
					list_for_each_entry_safe(client, next, &writers, node) {
						if (client->sq.sq_node == pkt.node)
							client_close_and_free(client);
					}
					list_for_each_entry_safe(client, next, &readers, node) {
						if (client->sq.sq_node == pkt.node)
							client_close_and_free(client);
					}
					break;
				case QRTR_TYPE_DEL_CLIENT:
					list_for_each_entry_safe(client, next, &writers, node) {
						if (client->sq.sq_node == pkt.node &&
						    client->sq.sq_port == pkt.port)
							client_close_and_free(client);
					}
					list_for_each_entry_safe(client, next, &readers, node) {
						if (client->sq.sq_node == pkt.node &&
						    client->sq.sq_port == pkt.port)
							client_close_and_free(client);
					}
					break;
				}
			} else {
				if (len < 2)
					continue;

				opcode = ((unsigned char)buf[0] << 8) | (unsigned char)buf[1];
				switch (opcode) {
				case OP_RRQ:
					handle_rrq(buf, (size_t)len, &sq);
					break;
				case OP_WRQ:
					handle_wrq(buf, (size_t)len, &sq);
					break;
				default:
					fprintf(stderr, "[TQFTP] unhandled op %d\n", opcode);
					break;
				}
			}
		}
	}

	list_for_each_entry_safe(client, next, &writers, node)
		client_close_and_free(client);
	list_for_each_entry_safe(client, next, &readers, node)
		client_close_and_free(client);

	close(fd);
	return ret;
}

int main(int argc __unused, char **argv __unused)
{
	int ret;

	do {
		ret = run_tqftpserv();
	} while (ret == -ENETRESET);

	return ret < 0 ? 1 : 0;
}
