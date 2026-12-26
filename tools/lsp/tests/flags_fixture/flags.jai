enum_flags Direction { north, east, south, west }
Direction d = Direction.north | Direction.east;
print(d.contains(Direction.south));
enum Level { low = 1, mid, high = 10 }
Level l = Level.high;
