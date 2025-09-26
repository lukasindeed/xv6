#include "kernel/types.h"
#include "user.h"

int main() {
	int f2c[2]; // father to child
	int c2f[2]; // child to father
	pipe(f2c);
	pipe(c2f);

	int parent_pid = getpid();
	int pid = fork();
	if (pid < 0) {
		fprintf(2, "fork failed\n");
		exit(1);
	}

	if (pid == 0) { // child
		close(f2c[1]); 
		close(c2f[0]); 

		char buf[8];
		int n = read(f2c[0], buf, sizeof(buf));
		if (n > 0) {
			printf("%d: received ping from pid %d\n", getpid(), parent_pid);
		}

		// 回复pong
		write(c2f[1], "pong", 4);

		close(f2c[0]);
		close(c2f[1]);
		exit(0);
	} else { // father
		// 关闭不用的管道端口
		close(f2c[0]); // father不读f2c
		close(c2f[1]); // father不写c2f

		// 发送ping
		write(f2c[1], "ping", 4);

		char buf[8];
		int n = read(c2f[0], buf, sizeof(buf));
		if (n > 0) {
			printf("%d: received pong from pid %d\n", getpid(), pid);
		}

		close(f2c[1]);
		close(c2f[0]);
		wait(0);
	}
	exit(0);
}
