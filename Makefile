CC = clang
CFLAGS = -O3 -march=native -Wall -Wextra
TARGET = qotro
SRC = src/qotro.c

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET)

clean:
	rm -f $(TARGET)
