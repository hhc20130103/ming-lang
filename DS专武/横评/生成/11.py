a, b = 1, 1
for _ in range(8):
    a, b = b, a + b
print(a)
