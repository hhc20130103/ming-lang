def is_perfect_number(n):
    if n <= 1:
        return False
    sum_of_factors = 1
    for i in range(2, int(n**0.5) + 1):
        if n % i == 0:
            sum_of_factors += i
            if i != n // i:
                sum_of_factors += n // i
    return sum_of_factors == n

count = 0
for num in range(1, 31):
    if is_perfect_number(num):
        count += 1
print(count)
