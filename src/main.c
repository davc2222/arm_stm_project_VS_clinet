#include <stdio.h> ////
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>

#define SERVER_PORT 1234
#define BIT_PATTERN_LENGTH 8
#define LOG_FILE "command_log.txt"
#define MAX_PENDING 10

const char *commands[] = {"TIMER", "UART", "SPI", "I2C", "ADC", "EXIT"};
 uint16_t current_test_id = 1;

typedef struct __attribute__((packed))
{
    uint16_t test_id;
    uint8_t tested_Peripheral;
    int16_t iterations_num;
    uint8_t bit_pattern_length;
    char bit_pattern[BIT_PATTERN_LENGTH];
    uint8_t cmd_crc;
} cmd_to_stm_t;


typedef struct
{
    uint16_t test_id;
    struct timeval sent_time;
    int active;
} pending_cmd_t;

pending_cmd_t pending_cmds[MAX_PENDING] = {0};

// Function to log commands to a file
void log_command(const char *msg)
{
    FILE *fp = fopen(LOG_FILE, "a");
    if (!fp)
        return;
    time_t now = time(NULL);
    char timestr[64];
    strftime(timestr, sizeof(timestr), "%F %T", localtime(&now));
    fprintf(fp, "[%s] %s\n", timestr, msg);
    fclose(fp);
}

// Function to add a command to the pending list
void add_pending(uint16_t id)
{
    for (int i = 0; i < MAX_PENDING; i++)
    {
        if (!pending_cmds[i].active)
        {
            pending_cmds[i].test_id = id;
            gettimeofday(&pending_cmds[i].sent_time, NULL);
            pending_cmds[i].active = 1;
            return;
        }
    }
}

// Function to remove a command from the pending list
void remove_pending(uint16_t id)
{
    for (int i = 0; i < MAX_PENDING; i++)
    {
        if (pending_cmds[i].active && pending_cmds[i].test_id == id)
        {
            pending_cmds[i].active = 0;
            return;
        }
    }
}

// Function to retrieve the time a command was sent
struct timeval *get_pending_time(uint16_t id)
{
    for (int i = 0; i < MAX_PENDING; i++)
    {
        if (pending_cmds[i].active && pending_cmds[i].test_id == id)
            return &pending_cmds[i].sent_time;
    }
    return NULL;
}

// CRC8 computation function (CRC-8-ATM in this case)
uint8_t compute_crc8(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++)
    {
        crc ^= p[i];
        for (int j = 0; j < 8; j++)
        {
            if (crc & 0x80)
                crc = (crc << 1) ^ 0x07;
            else
                crc <<= 1;
        }
    }
    return crc;
}

// Function to display the command menu
void display_menu()
{
    printf("\n--- Commands ---\n");
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
        printf("%zu %s\n", i + 1, commands[i]);
    printf("Select command: ");
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <STM32_IP>\n", argv[0]);
        return 1;
    }

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0)
    {
        perror("socket");
        return 1;
    }

    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    if (inet_pton(AF_INET, argv[1], &server_addr.sin_addr) != 1)
    {
        fprintf(stderr, "Invalid IP\n");
        return 1;
    }

    fd_set readfds;
    int maxfd = sock > STDIN_FILENO ? sock : STDIN_FILENO;

    cmd_to_stm_t cmd;
    char input[100], recvbuf[256];
    struct sockaddr_in from_addr;
    socklen_t fromlen = sizeof(from_addr);

    // Display menu initially
    display_menu();

    while (1)
    {
        FD_ZERO(&readfds);
        FD_SET(STDIN_FILENO, &readfds); // Listen for user input
        FD_SET(sock, &readfds);         // Listen for server responses

        struct timeval timeout = {0, 500000}; // Set timeout for select (0.5 seconds)

        int ret = select(maxfd + 1, &readfds, NULL, NULL, &timeout);
        if (ret < 0)
        {
            perror("select");
            continue;
        }

        // Handling server response
        if (ret > 0 && FD_ISSET(sock, &readfds))
        {
            ssize_t r = recvfrom(sock, recvbuf, sizeof(recvbuf) - 1, 0, (struct sockaddr *)&from_addr, &fromlen);
            if (r > 0)
            {
                printf("\nReceived %zd bytes from server:\n", r);
                for (ssize_t i = 0; i < r; i++)
                {
                    printf("%02X ", (unsigned char)recvbuf[i]);
                }
                printf("\n");
               
                if (r >= 2)
                {
                    uint16_t resp_id;
                    memcpy(&resp_id, recvbuf, 2);
                    resp_id = ntohs(resp_id);
                    struct timeval *sent = get_pending_time(resp_id);
                    if (sent)
                    {
                        struct timeval now;
                        gettimeofday(&now, NULL);
                        long ms = (now.tv_sec - sent->tv_sec) * 1000 + (now.tv_usec - sent->tv_usec) / 1000;
                        printf("\nResponse ID %d: RTT: %ld ms\n", resp_id, ms);
                        char logmsg[256];
                        snprintf(logmsg, sizeof(logmsg), "Response received for ID %d in %ld ms", resp_id, ms);
                        log_command(logmsg);
                        remove_pending(resp_id);
                    }
                    else
                    {
                        printf("\nResponse with unknown ID: %s\n", recvbuf);
                        log_command("Response with unknown ID received");
                    }
                    display_menu(); // להחזיר תפריט אחרי ACK
                }
                else
                {
                    printf("\nShort response: %s\n", recvbuf);
                    log_command("Short response received");
                }
            }
        }

        // Handling user input
        if (ret > 0 && FD_ISSET(STDIN_FILENO, &readfds))
        {
            if (!fgets(input, sizeof(input), stdin))
                continue;

            int choice = atoi(input);
            if (choice < 1 || choice > (int)(sizeof(commands) / sizeof(commands[0])))
            {
                printf("Invalid choice.\n");
                continue;
            }

            if (strcmp(commands[choice - 1], "EXIT") == 0)
            {
                printf("Exiting...\n");
                break;
            }

            printf("Iterations: ");
            fflush(stdout);
            if (!fgets(input, sizeof(input), stdin))
                continue;
            int iter = atoi(input);
            if (iter < 1)
                iter = 1;

            // Prepare the command to send
            memset(&cmd, 0, sizeof(cmd));
             uint16_t sent_id = current_test_id;

            cmd.test_id = htons(sent_id);

            current_test_id++;
            if (current_test_id == 0)
                current_test_id = 1;

            cmd.tested_Peripheral = choice ;
            cmd.iterations_num = htons(iter);
            cmd.bit_pattern_length = BIT_PATTERN_LENGTH;
            memset(cmd.bit_pattern, 0x55, BIT_PATTERN_LENGTH);
            cmd.cmd_crc = compute_crc8(&cmd, sizeof(cmd) - 1);

           ssize_t sent = sendto(sock, &cmd, sizeof(cmd), 0, (struct sockaddr *)&server_addr, sizeof(server_addr));
            if (sent < 0)
            {
                perror("sendto");
            }
            else
            {
               printf("Sent command ID %u\n", sent_id);
                char logmsg[256];
                snprintf(logmsg, sizeof(logmsg), "Sent command ID %d, Peripheral %s, Iter %d", sent_id, commands[cmd.tested_Peripheral], iter);
                log_command(logmsg);
                 add_pending(sent_id);
            }

            // After sending the command, re-display the menu
            display_menu();
        }
    }

    close(sock);
    return 0;
}
