scores = [95, 88, 72, 60, 45, 91, 83]
total_count = len(scores)
pass_count = 0
total_score = 0
highest = scores[0]
for score in scores:
    total_score += score
    if score > highest:
        highest = score
    if score >= 60:
        pass_count += 1
average = total_score / total_count
print(f"总分={total_score} 均值={average} 最高={highest} 及格率={pass_count / total_count}")
