// 论坛·HTTP+路由 —— Java 端单文件源码启动版（JRE-only 约束：模块划分同三端，Json/Store 并入；对比表如实记录）（薄壳+分派；读体按 Content-Length、异常显影——工程五踩坑成规）
import com.sun.net.httpserver.HttpServer;
import com.sun.net.httpserver.HttpExchange;
import java.io.*;
import java.net.InetSocketAddress;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.Executors;

public class Forum {
    // ── Json 工具（原独立文件，JRE-only 合并；模块划分不变）──
    static String esc(String v) {
        return v.replace("\\", "\\\\").replace("\"", "\\\"")
                .replace("\n", "\\n").replace("\r", "\\r");
    }
    static String obj(Map<String, String> m) {
        StringBuilder b = new StringBuilder("{");
        boolean 首 = true;
        for (var e : m.entrySet()) {
            if (!首) b.append(",");
            b.append("\"").append(esc(e.getKey())).append("\":\"")
             .append(esc(String.valueOf(e.getValue()))).append("\"");
            首 = false;
        }
        return b.append("}").toString();
    }
    static Map<String, String> parse(String j) {
        Map<String, String> m = new LinkedHashMap<>();
        var 匹 = java.util.regex.Pattern.compile("\"([^\"]+)\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"").matcher(j);
        while (匹.find()) {
            String v = 匹.group(2);
            if (v == null) v = "";
            m.put(匹.group(1), v.replace("\\n", "\n").replace("\\r", "\r")
                    .replace("\\\"", "\"").replace("\\\\", "\\"));
        }
        return m;
    }

    // ── Store 存储层（原独立文件，JRE-only 合并）──
    static final String 数据文件 = "/tmp/论坛93.jsonl";
    record 库(List<Map<String, String>> 帖子, List<Map<String, String>> 回帖) {}
    static synchronized 库 载库() throws IOException {
        List<Map<String, String>> 帖 = new ArrayList<>(), 回 = new ArrayList<>();
        if (java.nio.file.Files.exists(java.nio.file.Path.of(数据文件))) {
            for (String 行 : java.nio.file.Files.readAllLines(java.nio.file.Path.of(数据文件), StandardCharsets.UTF_8)) {
                if (行.length() < 2) continue;
                Map<String, String> m = parse(行.substring(2));
                if (行.charAt(0) == '帖') 帖.add(m);
                else if (行.charAt(0) == '回') 回.add(m);
            }
        }
        return new 库(帖, 回);
    }
    static synchronized void 存库(库 k) throws IOException {
        StringBuilder b = new StringBuilder();
        for (var m : k.帖子()) b.append("帖").append(obj(m)).append("\n");
        for (var m : k.回帖()) b.append("回").append(obj(m)).append("\n");
        java.nio.file.Files.writeString(java.nio.file.Path.of(数据文件), b.toString(), StandardCharsets.UTF_8);
    }
    static int 下一号(List<Map<String, String>> 列) {
        return 列.stream().mapToInt(m -> Integer.parseInt(m.get("id"))).max().orElse(0) + 1;
    }
    static String 现日() {
        return java.time.LocalDateTime.now().format(java.time.format.DateTimeFormatter.ofPattern("yyyy-MM-dd HH:mm"));
    }

    static void 答(HttpExchange x, int 码, String 体) throws IOException {
        byte[] b = 体.getBytes(StandardCharsets.UTF_8);
        x.getResponseHeaders().set("Content-Type", "application/json; charset=utf-8");
        x.getResponseHeaders().set("Access-Control-Allow-Origin", "*");
        x.getResponseHeaders().set("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
        x.getResponseHeaders().set("Access-Control-Allow-Headers", "Content-Type");
        x.sendResponseHeaders(码, b.length);
        x.getResponseBody().write(b);
        x.close();
    }

    static String 读体(HttpExchange x) throws IOException {
        String 头长 = x.getRequestHeaders().getFirst("Content-length");
        int 长 = (头长 == null) ? 0 : Integer.parseInt(头长);
        return new String(x.getRequestBody().readNBytes(长), StandardCharsets.UTF_8);
    }

    static String 列JSON(List<Map<String, String>> 列) {
        return "[" + 列.stream().map(Forum::obj).reduce((p, q) -> p + "," + q).orElse("") + "]";
    }

    public static void main(String[] a) throws IOException {
        HttpServer 服 = HttpServer.create(new InetSocketAddress(8093), 0);
        服.setExecutor(Executors.newSingleThreadExecutor());
        服.createContext("/", x -> {
            try {
                String 方法 = x.getRequestMethod(), 路 = x.getRequestURI().getPath();
                if (方法.equals("OPTIONS")) { 答(x, 200, "{}"); return; }
                库 k = 载库();
                if (方法.equals("GET") && 路.equals("/api/posts")) {
                    StringBuilder b = new StringBuilder("[");
                    boolean 首 = true;
                    for (var 每 : k.帖子()) {
                        if (!首) b.append(",");
                        首 = false;
                        int 数 = 0;
                        for (var 回 : k.回帖()) if (回.get("帖id").equals(每.get("id"))) 数++;
                        var 新 = new LinkedHashMap<>(每);
                        新.put("回帖数", String.valueOf(数));
                        b.append(obj(新));
                    }
                    答(x, 200, b.append("]").toString());
                    return;
                }
                String 体 = 读体(x);
                if (方法.equals("POST") && 路.equals("/api/posts")) {
                    var 项 = parse(体);
                    var 记 = new LinkedHashMap<String, String>();
                    记.put("id", String.valueOf(下一号(k.帖子())));
                    记.put("作者", 项.get("作者")); 记.put("标题", 项.get("标题"));
                    记.put("内容", 项.get("内容")); 记.put("时间", 现日());
                    k.帖子().add(记); 存库(k);
                    答(x, 200, obj(记)); return;
                }
                if (方法.equals("GET") && 路.startsWith("/api/posts/")) {
                    String 号 = 路.substring("/api/posts/".length());
                    for (var 每 : k.帖子()) {
                        if (每.get("id").equals(号)) {
                            StringBuilder b = new StringBuilder("{\"帖\":").append(obj(每)).append(",\"回帖\":[");
                            boolean 首 = true;
                            for (var 回 : k.回帖()) {
                                if (回.get("帖id").equals(号)) {
                                    if (!首) b.append(",");
                                    首 = false;
                                    b.append(obj(回));
                                }
                            }
                            答(x, 200, b.append("]}").toString()); return;
                        }
                    }
                    答(x, 404, "{\"错\":\"没有这个帖子\"}"); return;
                }
                if (方法.equals("POST") && 路.startsWith("/api/posts/") && 路.endsWith("/replies")) {
                    String 号 = 路.substring("/api/posts/".length(), 路.length() - "/replies".length());
                    var 项 = parse(体);
                    var 记 = new LinkedHashMap<String, String>();
                    记.put("id", String.valueOf(下一号(k.回帖())));
                    记.put("帖id", 号); 记.put("作者", 项.get("作者"));
                    记.put("内容", 项.get("内容")); 记.put("时间", 现日());
                    k.回帖().add(记); 存库(k);
                    答(x, 200, obj(记)); return;
                }
                if (方法.equals("DELETE") && 路.startsWith("/api/posts/")) {
                    String 号 = 路.substring("/api/posts/".length());
                    k.帖子().removeIf(m -> m.get("id").equals(号));
                    k.回帖().removeIf(m -> m.get("帖id").equals(号));
                    存库(k);
                    答(x, 200, "{\"好\":1}"); return;
                }
                答(x, 404, "{\"错\":\"没有这个路径：" + 路 + "\"}");
            } catch (Exception e) {
                e.printStackTrace();
                try { 答(x, 500, "{\"错\":\"" + esc(String.valueOf(e)) + "\"}"); } catch (IOException ignored) {}
            }
        });
        服.start();
        System.out.println("Java 论坛后端听 8093（多文件版）");
    }
}
