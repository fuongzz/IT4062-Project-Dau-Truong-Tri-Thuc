# Đấu Trường Tri Thức

Đồ án cuối kỳ môn **Thực hành lập trình mạng (IT4062)**.

Đấu Trường Tri Thức là trò chơi trắc nghiệm nhiều người chơi qua mạng, hỗ trợ tối đa **100 người tham gia trong một cuộc chơi**. Người chơi cạnh tranh bằng kiến thức và tốc độ trả lời để trở thành người chơi chính, tích lũy điểm và giành chiến thắng.

## 1. Mục tiêu đề tài

- Xây dựng ứng dụng trò chơi theo mô hình client–server.
- Hỗ trợ nhiều người chơi kết nối và tham gia đồng thời.
- Trao đổi câu hỏi, câu trả lời và kết quả giữa máy chủ với các máy khách.
- Quản lý thời gian trả lời, vai trò, điểm số và trạng thái bị loại của từng người chơi.
- Đồng bộ diễn biến cuộc chơi cho tất cả người tham gia.

## 2. Quy định chung

- Người chơi phải đăng ký thông tin trước khi tham gia.
- Mỗi cuộc chơi có tối đa **100 người chơi**.
- Mỗi người chơi bắt đầu với **10 điểm**.
- Câu hỏi được đưa ra dưới hình thức **trắc nghiệm**.
- Trong lượt chơi chính thức, có một **người chơi chính**; những người còn lại là **người chơi phụ**.
- Người bị loại không tiếp tục trả lời trong cuộc chơi hiện tại.

## 3. Luật chơi

### 3.1. Chọn người chơi chính ban đầu

Khi bắt đầu cuộc chơi, tất cả người chơi nhận cùng một câu hỏi trắc nghiệm. Người **trả lời đúng nhanh nhất** được chọn làm người chơi chính; những người còn lại trở thành người chơi phụ. Máy chủ xác định tốc độ trả lời theo thời điểm nhận được câu trả lời hợp lệ; nếu thời điểm trùng nhau, thứ tự máy chủ tiếp nhận được dùng để phân định.

Trong bản hiện tại, vòng chọn có 30 giây chung. Máy chủ chỉ nhận câu trả lời hợp lệ đầu tiên của mỗi người và công bố vai trò ngay khi có người trả lời đúng. Nếu tất cả đã trả lời sai hoặc hết 30 giây mà chưa có câu đúng, máy chủ đổi câu hỏi.

Nếu không có ai trả lời đúng, máy chủ gửi một câu hỏi mở đầu mới và lặp lại vòng chọn người chơi chính cho đến khi có người trả lời đúng. Vòng chọn lại không làm thay đổi điểm và không loại người chơi vì trả lời sai hoặc hết giờ.

### 3.2. Thời gian trả lời mỗi lượt

Tất cả người chơi nhận cùng một câu hỏi trắc nghiệm trong mỗi lượt.

| Vai trò | Thời gian suy nghĩ và trả lời |
| --- | --- |
| Người chơi phụ | 30 giây |
| Người chơi chính | 60 giây |

Hết thời gian mà chưa trả lời được tính là trả lời sai. Máy chủ chốt lượt ngay khi tất cả người chơi còn tham gia đã gửi đáp án hợp lệ. Nếu vẫn còn người chưa trả lời, máy chủ chốt sau khi hết 30 giây dành cho người phụ và người chính đã trả lời, bỏ qua hoặc hết 60 giây.

### 3.3. Người chơi chính trả lời đúng

- Người chơi chính nhận thêm số điểm bằng **tổng số điểm hiện có của tất cả người chơi phụ trả lời sai**.
- Những người chơi phụ trả lời sai hoặc hết giờ bị loại khỏi cuộc chơi.
- Những người chơi phụ trả lời đúng tiếp tục tham gia.
- Nếu **không có người chơi phụ nào trả lời đúng**, người chơi chính chiến thắng.

### 3.4. Người chơi chính trả lời sai

- Người chơi chính bị loại khỏi cuộc chơi.
- Những người chơi phụ trả lời sai hoặc hết giờ cũng bị loại. Toàn bộ số điểm hiện có của người chơi chính được **chia đều cho những người chơi phụ trả lời đúng**.
- Người chơi phụ **trả lời đúng nhanh nhất** trở thành người chơi chính ở lượt tiếp theo.
- Nếu **không có người chơi phụ nào trả lời đúng**, cuộc chơi kết thúc và **không có người chiến thắng**.

### 3.5. Người chơi chính bỏ qua câu hỏi

Mỗi người chơi có tổng cộng **2 lần được phép bỏ qua trong một cuộc chơi**, chỉ sử dụng được khi đang là người chơi chính. Số lượt bỏ qua đã dùng được giữ nguyên qua các lần đảm nhận vai trò. Người chơi chính có thể gửi yêu cầu bỏ qua trong 60 giây của mình. Máy chủ ghi nhận lựa chọn bỏ qua và chốt câu trả lời ngay khi tất cả người chơi phụ còn tham gia đã gửi đáp án, kể cả trước khi hết 30 giây dành cho người phụ. Nếu vẫn còn người phụ chưa trả lời, máy chủ chốt khi hết 30 giây hoặc khi tất cả người phụ còn tham gia đã trả lời. Sau đó, câu hỏi mới bắt đầu một lượt thời gian mới. Với mỗi câu hỏi, lựa chọn hợp lệ đầu tiên của người chơi chính (trả lời hoặc bỏ qua) được ghi nhận; người chơi không thể đổi lựa chọn sau đó.

- Nếu có người chơi phụ trả lời đúng, người chơi chính giữ lại một nửa số điểm hiện có; nửa điểm còn lại cùng với tổng điểm của người chơi phụ trả lời sai được chia đều cho những người chơi phụ trả lời đúng. Người chơi phụ trả lời sai hoặc hết giờ bị loại.
- Nếu không có người chơi phụ nào trả lời đúng, không có điểm nào được chuyển. Người chơi chính giữ nguyên điểm và chiến thắng vì là người duy nhất còn lại; những người chơi phụ trả lời sai hoặc hết giờ bị loại.

### 3.6. Công thức tính điểm

Ký hiệu:

- `P`: điểm của người chơi chính trước khi xử lý kết quả lượt.
- `W`: tổng điểm trước khi xử lý kết quả lượt của những người chơi phụ trả lời sai hoặc hết giờ.
- `C`: số người chơi phụ trả lời đúng.
- `R`: số người chơi phụ trả lời đúng được nhận điểm khi người chơi chính trả lời sai.
- `H`: số điểm người chơi chính giữ lại khi bỏ qua, được tính bằng `floor(100 * P / 2) / 100`.

Trong công thức trên, `floor(x)` là lấy số nguyên xuống; vì điểm được tính theo đơn vị `0,01`, `H` được làm tròn xuống đến `0,01` điểm.

| Tình huống | Cách tính |
| --- | --- |
| Người chơi chính trả lời đúng | Điểm mới của người chơi chính = `P + W` |
| Người chơi chính trả lời sai, có người trả lời đúng | Toàn bộ `P` được chia đều cho `R` người chơi phụ trả lời đúng; phần dư `0,01` được phát theo thứ tự trả lời đúng nhanh nhất |
| Người chơi chính bỏ qua, có người chơi phụ trả lời đúng | Người chơi chính giữ lại `H`; quỹ chia là `P - H + W`, chia đều cho `C` người chơi phụ trả lời đúng; phần dư `0,01` được phát theo thứ tự trả lời đúng nhanh nhất |
| Người chơi chính bỏ qua, không có người chơi phụ trả lời đúng | Không chuyển điểm; người chơi chính giữ nguyên `P` và chiến thắng |

Điểm được lưu đến **2 chữ số thập phân** và tính theo đơn vị `0,01`. Khi chia điểm, phần dư được phát từng `0,01` cho những người nhận theo thứ tự trả lời đúng nhanh nhất. Khi bỏ qua, nếu `100 * P` là số lẻ, điểm người chơi chính giữ lại được làm tròn xuống đến `0,01`; phần còn lại được đưa vào quỹ chia.

**Ví dụ 1:** Người chơi chính có 40 điểm và sử dụng quyền bỏ qua. Có 2 người chơi phụ trả lời đúng; tổng điểm của những người chơi phụ trả lời sai là 20. Người chơi chính còn 20 điểm, mỗi người chơi phụ trả lời đúng nhận thêm `(20 + 20) / 2 = 20` điểm.

**Ví dụ 2:** 10 điểm chia cho 3 người chơi phụ trả lời đúng thì người trả lời đúng nhanh nhất nhận 3,34 điểm, hai người còn lại mỗi người nhận 3,33 điểm.

## 4. Luồng cuộc chơi

1. Người chơi đăng ký thông tin và tham gia cuộc chơi.
2. Máy chủ gửi câu hỏi chọn người chơi chính cho tất cả người tham gia; nếu không ai trả lời đúng, máy chủ gửi câu hỏi mới và lặp lại vòng chọn.
3. Máy chủ xác định người trả lời đúng nhanh nhất và thông báo vai trò.
4. Máy chủ gửi câu hỏi của lượt chơi, quản lý giới hạn 30 giây và 60 giây theo vai trò.
5. Máy chủ tiếp nhận câu trả lời hoặc yêu cầu bỏ qua của người chơi chính.
6. Máy chủ xử lý kết quả, cập nhật điểm, người bị loại và người chơi chính của lượt tiếp theo.
7. Kết quả được gửi đến các máy khách. Cuộc chơi tiếp tục hoặc kết thúc theo luật.

## 5. Chức năng chính

### Máy chủ (server)

- Tiếp nhận và quản lý kết nối của tối đa 100 người chơi trong một cuộc chơi.
- Tiếp nhận thông tin đăng ký và quản lý danh sách người chơi.
- Quản lý câu hỏi trắc nghiệm và đáp án đúng.
- Điều phối các giai đoạn của cuộc chơi và thời gian trả lời.
- Xác định thứ tự trả lời đúng để chọn người chơi chính.
- Kiểm tra quyền bỏ qua, tính điểm và xử lý trạng thái bị loại.
- Gửi thông báo vai trò, câu hỏi, kết quả và kết thúc cuộc chơi đến các máy khách.
- Ghi nhật ký kết nối, tài khoản, diễn biến ván chơi và lỗi.

### Máy khách (client)

- Kết nối đến máy chủ và gửi thông tin đăng ký.
- Hiển thị câu hỏi, lựa chọn trả lời và thời gian còn lại.
- Gửi câu trả lời của người chơi đến máy chủ.
- Hiển thị vai trò, điểm số và trạng thái của người chơi.
- Cho phép người chơi chính sử dụng quyền bỏ qua và xem số lượt bỏ qua còn lại.
- Hiển thị kết quả từng lượt và kết quả cuối cuộc chơi.

## 6. Các quy ước đã thống nhất

1. Hết thời gian mà chưa trả lời có được tính là trả lời sai hay không.
   - Có. Hết thời gian mà chưa trả lời được tính là trả lời sai và được xử lý theo luật của tình huống đó.
2. Cách xác định người nhanh nhất, xử lý thời điểm trả lời trùng nhau và độ trễ mạng.
   - Máy chủ căn cứ vào thời điểm nhận được câu trả lời hợp lệ. Nếu thời điểm nhận trùng nhau, thứ tự máy chủ tiếp nhận được dùng để phân định.
3. Cách chọn người chơi chính nếu không ai trả lời đúng câu hỏi mở đầu.
   - Máy chủ gửi câu hỏi mở đầu mới và lặp lại vòng chọn người chơi chính cho đến khi có người trả lời đúng. Vòng chọn lại không làm thay đổi điểm và không loại người chơi vì trả lời sai hoặc hết giờ.
4. Khi người chơi chính trả lời sai, người chơi phụ trả lời sai có bị loại hay không và những ai được tính là “còn lại” để chia điểm.
   - Người chơi chính và người chơi phụ trả lời sai hoặc hết giờ đều bị loại. Điểm của người chơi chính được chia đều cho những người chơi phụ trả lời đúng; người trả lời đúng nhanh nhất trở thành người chơi chính tiếp theo. Nếu không có người chơi phụ trả lời đúng, cuộc chơi kết thúc mà không có người chiến thắng.
5. Khi bỏ qua câu hỏi, cách xử lý nếu không có người chơi phụ trả lời đúng và trạng thái của những người chơi phụ trả lời sai.
   - Nếu có người chơi phụ trả lời đúng, người chơi chính giữ lại một nửa điểm; nửa điểm còn lại cùng với tổng điểm của người trả lời sai được chia đều cho những người trả lời đúng. Người chơi phụ trả lời sai hoặc hết giờ bị loại. Nếu không có ai trả lời đúng, không chuyển điểm; người chơi chính giữ nguyên điểm và chiến thắng vì là người duy nhất còn lại. Người chơi phụ trả lời sai hoặc hết giờ bị loại.
6. Hai quyền bỏ qua được tính theo từng người chơi hay theo mỗi lần đảm nhận vai trò người chơi chính.
   - Mỗi người chơi có tổng cộng 2 lượt bỏ qua trong một cuộc chơi, chỉ dùng được khi đang là người chơi chính. Số lượt đã dùng được giữ nguyên qua các lần đảm nhận vai trò.
7. Thời điểm được yêu cầu bỏ qua và cách xử lý câu trả lời đã gửi khi chuyển câu hỏi.
   - Người chơi chính có thể gửi yêu cầu bỏ qua trong 60 giây trả lời của mình. Lựa chọn hợp lệ đầu tiên của người chơi chính (trả lời hoặc bỏ qua) được ghi nhận và không thể đổi sau đó. Khi người chơi chính bỏ qua, máy chủ chốt ngay nếu tất cả người chơi phụ còn tham gia đã trả lời; nếu chưa, máy chủ chốt sau khi hết 30 giây dành cho người phụ. Máy chủ xử lý theo luật bỏ qua ở mục 3.5. Câu hỏi mới bắt đầu lượt thời gian mới: 30 giây cho người chơi phụ và 60 giây cho người chơi chính.
8. Cách biểu diễn điểm lẻ, làm tròn và xử lý phần dư khi chia điểm.
   - Điểm được lưu đến 2 chữ số thập phân và tính theo đơn vị `0,01`. Phần dư khi chia được phát từng `0,01` cho người nhận theo thứ tự trả lời đúng nhanh nhất. Khi bỏ qua, nếu `100 * P` là số lẻ, điểm người chơi chính giữ lại được làm tròn xuống đến `0,01`; phần còn lại được đưa vào quỹ chia.
9. Cách xử lý khi người chơi mất kết nối hoặc rời cuộc chơi.
   - Trong lượt chơi, người mất kết nối hoặc rời cuộc chơi được xem như không trả lời/hết giờ và bị xử lý như trả lời sai theo luật của tình huống đó.

## 7. Trạng thái dự án

- Client và server trao đổi lệnh văn bản theo dòng qua TCP. Server dùng `select()` với socket nonblocking và quản lý tối đa 100 kết nối đồng thời.
- Đã triển khai đăng ký, đăng nhập và đăng xuất trên terminal. Tài khoản được lưu qua các lần khởi động. Phiên đăng nhập gắn với kết nối và được giải phóng khi đăng xuất hoặc ngắt kết nối.
- Đã triển khai một phòng chờ chung. Client nhận cập nhật số người và quyền chủ phòng. Chủ phòng có thể bắt đầu khi có ít nhất hai người và ngân hàng câu hỏi hợp lệ. Vòng chọn phát cùng câu mở màn cho mọi người, nhận đáp án và công bố người chính, người phụ. Các lượt chính thức dùng hạn 30/60 giây. Khi người chính trả lời đúng, server cộng điểm, loại người phụ sai hoặc hết giờ và phát câu tiếp theo hoặc công bố người thắng. Khi người chính trả lời sai, hết giờ hoặc mất kết nối, server chia quỹ điểm của người chính cho các phụ đúng, đổi vai hoặc kết thúc ván. Người chính có thể dùng quyền bỏ qua. Server áp dụng cách chia điểm và kết thúc ván theo mục 3.5.
- `make test` chạy ba bộ kiểm thử client, tài khoản và server, gồm ghép/tách dòng TCP, gửi thiếu byte, từ chối phiên trùng, xử lý lượt chơi và ghi nhật ký.
- `make coverage` đo line coverage của mã trong `src/` qua cả ba bộ kiểm thử; `make coverage-check` báo lỗi nếu tỷ lệ không vượt 90%.
- `make test-load` chạy kiểm thử chịu tải với 100 client giả lập: đủ các nhánh tính điểm, từ chối kết nối thứ 101, client đọc chậm và dòng lệnh gửi dở.

## 8. Chạy thử tài khoản và phòng chờ trên terminal

Bản hiện tại dùng C, TCP và libsodium trên Linux/Ubuntu, WSL hoặc macOS. Server quản lý tối đa **100 kết nối TCP đồng thời** qua `select()`, cổng `8080`. Client kết nối `127.0.0.1`.

Cài công cụ biên dịch và thư viện (một lần):

```bash
# Ubuntu / WSL
sudo apt update
sudo apt install build-essential libsodium-dev

# macOS (Homebrew)
brew install libsodium
```

Tại **thư mục gốc repo**, biên dịch, chạy kiểm thử và chạy server:

```bash
make          # biên dịch src/server và src/client
make test     # biên dịch và chạy 3 bộ kiểm thử
./src/server
```

Mở terminal thứ hai, cũng tại thư mục gốc repo:

```bash
./src/client
```

Khi cần dọn các file đã biên dịch, chạy `make clean`. Muốn chạy lại sau khi dọn thì dùng `make` trước. Lệnh này không xóa dữ liệu tài khoản hoặc nhật ký.

Menu chính có `1. Đăng ký` và `2. Đăng nhập`; lựa chọn khác sẽ báo lỗi. Nhập `/back` tại các bước đăng ký/đăng nhập để quay lại menu. Dùng Ctrl+D ở dòng nhập trống hoặc Ctrl+C để thoát client.

- Tên đăng nhập: 3–20 ký tự ASCII thuộc `A–Z`, `a–z`, `0–9`, `_`; **phân biệt hoa thường**, đồng thời là tên hiển thị. `An123` và `an123` là hai tài khoản khác nhau.
- Mật khẩu: 8–64 ký tự, chỉ gồm `A–Z`, `a–z`, `0–9`; có ít nhất một chữ hoa, một chữ thường và một chữ số. Khoảng trắng, dấu `_`, ký tự đặc biệt và chữ có dấu đều không hợp lệ.
- Đăng ký cần xác nhận mật khẩu. Thành công thì quay về menu để đăng nhập. Đăng nhập sai thì báo lỗi và về menu chính. Đăng nhập thành công thì hiện lời chào và mở menu `1. Vào phòng chờ` và `2. Đăng xuất`. Đăng xuất đưa người dùng về menu chính trên cùng kết nối. Mỗi tài khoản chỉ có một phiên hoạt động. Phiên được giải phóng khi đăng xuất hoặc ngắt kết nối.

Server tự tạo `data/accounts.tsv`. Luôn chạy từ gốc repo như trên để dùng chung một file dữ liệu. Mỗi dòng gồm `id`, `username`, `password_hash`, phân cách bằng tab; không có dòng tiêu đề. Mật khẩu được băm Argon2id bằng libsodium; chuỗi lưu chứa cả salt và tham số băm. Tài khoản vẫn còn khi khởi động lại server.

Thư mục `data/` được Git bỏ qua, nên tài khoản và nhật ký cục bộ không được đưa lên GitHub. Bản clone mới sẽ được server tạo dữ liệu riêng khi chạy.

### Nhật ký máy chủ

Server ghi nối tiếp vào `data/server.log`. Mỗi dòng có thời gian theo múi giờ máy chủ, mức log và sự kiện: kết nối, tài khoản, phòng chờ, ván chơi, đáp án, điểm, kết quả và các lỗi. Điểm trong log tính theo đơn vị `0,01`; mã kết nối chỉ duy nhất trong một lần chạy server. Log không ghi mật khẩu, hash hoặc nội dung lệnh thô.

Xem log bằng `tail -f data/server.log`. Nếu không mở được file, server báo lỗi và không khởi động; nếu ghi hoặc đóng file lỗi, server báo trên stderr. Khi ghi lỗi, server tiếp tục phục vụ nhưng không ghi thêm log trong lần chạy đó: cần kiểm tra quyền truy cập, dung lượng đĩa rồi khởi động lại. File log không tự xoay vòng, người quản trị cần theo dõi dung lượng và bảo vệ quyền truy cập. Việc ghi và xả log đồng bộ có thể ảnh hưởng hiệu năng khi tải cao.

### Đo coverage

Tại thư mục gốc repo:

```bash
make coverage         # build bản đo, chạy 3 bộ kiểm thử, in tỷ lệ theo từng file trong src/
make coverage-check   # như trên, báo lỗi nếu line coverage tổng không vượt 90%
```

Kết quả nằm trong `build/coverage/` (đã được Git bỏ qua). Mỗi lần chạy xóa số liệu cũ trước khi đo. Nếu một bộ kiểm thử lỗi, lệnh dừng và không tính coverage. Một dòng được tính là đã phủ nếu bất kỳ bộ kiểm thử nào chạy tới nó. Đúng 90% vẫn tính là không đạt. Đổi ngưỡng bằng `make coverage-check COV_MIN=<số>`. Nếu build bằng clang trên Linux, dùng `make coverage-check GCOV="llvm-cov gcov"`.

### Kiểm thử chịu tải

Chạy server ở một thư mục riêng để tài khoản và nhật ký kiểm thử không lẫn với dữ liệu demo:

```bash
mkdir -p ../load-run && cp questions.txt ../load-run/
cd ../load-run && ../IT4062-Project-Dau-Truong-Tri-Thuc/src/server
```

Mở terminal khác tại thư mục gốc repo, không để client nào khác kết nối tới server này, rồi chạy:

```bash
make test-load
```

Lệnh tạo các tài khoản `load_000`–`load_099` (chạy lại không tạo trùng), sau đó chạy lần lượt:

| Phần | Kiểm tra |
| --- | --- |
| `round` | 100 người chơi qua 4 lượt: người chính đúng, người chính sai, bỏ qua, thắng; đối chiếu từng dòng `ROUND_RESULT` với công thức điểm |
| `capacity 101` | Kết nối thứ 101 bị từ chối, các kết nối cũ vẫn được phục vụ, server nhận kết nối mới sau khi đóng hết |
| `slow` | Client không đọc dữ liệu bị đóng khi đầy bộ đệm, client khác vẫn được phục vụ |
| `partial` | Lệnh gửi làm hai lần vẫn được ghép đúng; dòng dài hơn 1023 byte làm kết nối bị đóng |

Chỉ phần `round` trả mã lỗi khi không đạt. Các phần còn lại in kết quả để đọc. Từng chế độ có thể chạy riêng, ví dụ `./tests/test_load login 100` đo 100 lượt đăng nhập đồng thời.

### Thử phòng chờ

Mở hai client và đăng nhập bằng hai tài khoản khác nhau. Chọn **Vào phòng chờ** trên cả hai. Màn hình chỉ hiển thị số người và các lựa chọn theo vai trò. Người vào đầu tiên là chủ phòng và có thể chọn **Bắt đầu cuộc thi** hoặc **Rời phòng**. Người chơi còn lại chỉ có mục **Rời phòng**.

Khi chủ phòng rời hoặc mất kết nối, người vào sớm nhất còn lại tự nhận quyền chủ phòng. Khi có ít nhất hai người và chủ phòng chọn bắt đầu, cả hai client hiện **Cuộc thi đã bắt đầu** và cùng một câu hỏi chọn người chơi chính. Mỗi người nhập một đáp án A–D trong 30 giây. Server công bố vai trò ngay khi nhận đáp án đúng đầu tiên. Nếu tất cả trả lời sai hoặc hết giờ mà chưa ai đúng, mọi người nhận câu khác.

Sau khi phân vai, mỗi người bắt đầu với **10 điểm và 2 quyền bỏ qua**. Các client đang thi nhận cùng một câu chính thức mới. Người phụ có **30 giây**, người chính có **60 giây**. Server chốt ngay khi tất cả người chơi còn tham gia đã trả lời. Nếu người chính dùng `/skip`, server trừ một quyền và chốt ngay nếu tất cả người phụ còn tham gia đã trả lời; nếu chưa, server chốt sau khi hết 30 giây dành cho người phụ. Mỗi người có hai quyền cho cả ván và giữ số quyền còn lại khi đổi câu hoặc đổi vai. Nếu vẫn còn người chưa trả lời, server chốt sau khi hết 30 giây của người phụ và người chính đã trả lời hoặc hết hạn. Khi người chính trả lời đúng, client hiện đáp án đúng và điểm mới. Người phụ trả lời sai, hết hạn hoặc mất kết nối trong lượt chuyển điểm cho người chính và bị loại. Người bị loại còn kết nối có thể theo dõi kết quả. Người chính giữ vai trò ở câu tiếp theo hoặc thắng nếu không còn người phụ đúng. Khi người chính sai hoặc hết giờ, điểm của người chính được chia cho người phụ đúng. Điểm của người phụ bị loại rời khỏi ván. Nếu còn nhiều người phụ đúng, người trả lời đúng nhanh nhất lên làm người chính. Nếu chỉ còn một người phụ đúng, người đó thắng. Nếu tất cả đều sai, ván kết thúc mà không có người thắng.

Sau khi công bố kết quả, tất cả người chơi còn kết nối, kể cả người đã bị loại, tự trở về phòng chờ. Chủ phòng vẫn là người vào phòng sớm nhất còn lại và có thể bắt đầu ván mới khi có ít nhất hai người. Khi ván mới bắt đầu, mỗi người có lại 10 điểm và 2 quyền bỏ qua. Có thể rời phòng qua menu hoặc thoát client bằng Ctrl+D hay Ctrl+C.

### Ngân hàng câu hỏi

Server đọc `questions.txt` từ thư mục gốc khi chủ phòng yêu cầu bắt đầu. File UTF-8 có một câu mỗi dòng, gồm ID số nguyên dương, nội dung, bốn lựa chọn theo thứ tự A–D và chữ cái đáp án đúng. Các trường cách nhau bằng tab. Nếu file thiếu hoặc không hợp lệ, phòng vẫn ở trạng thái chờ.

Các câu được xáo trộn đầu ván và lấy theo thứ tự đã xáo. Khi dùng hết một vòng, server xáo lại và tránh để câu đầu vòng mới trùng câu vừa hỏi nếu có ít nhất hai câu.

### Giao thức tài khoản, phòng chờ và câu hỏi

Client hiển thị menu tại terminal rồi gửi một lệnh văn bản. Mỗi lệnh và phản hồi kết thúc bằng LF (`\n`). Server cũng chấp nhận lệnh kết thúc bằng CRLF. Mỗi dòng lệnh có tối đa 1023 byte trước LF. Server đóng kết nối nếu một dòng vượt giới hạn này.

Server xếp phản hồi và thông báo vào cùng một bộ đệm gửi cho mỗi client. Nếu bộ đệm đầy vì client đọc quá chậm, server đóng kết nối đó.

| Lệnh | Phản hồi khi thành công |
| --- | --- |
| `REGISTER <username> <password>` | `200 OK` |
| `LOGIN <username> <password>` | `200 OK` |
| `LOGOUT` | `200 OK` |
| `JOIN_GAME` | `200 OK` |
| `LEAVE_GAME` | `200 OK` |
| `START_GAME` | `200 OK` |
| `ANSWER <game_id> <round_id> <A–D>` | `200 OK` |
| `SKIP <game_id> <round_id>` | `200 OK` |

Server tự gửi `LOBBY <số_người> <HOST|PLAYER>` cho người trong phòng mỗi khi trạng thái phòng đổi, và `GAME_STARTED` khi cuộc thi bắt đầu. Bản tin `QUESTION` chứa ID cuộc, ID lượt, ID câu hỏi, thời hạn tính bằng giây, nội dung và bốn lựa chọn; các trường phân cách bằng tab. Server giữ đáp án đúng. Khi đổi câu, client nhận `SELECTION_RETRY` rồi đến `QUESTION` của lượt mới. Khi chọn được người chính, server gửi `ROLE <MAIN|SECONDARY> <tên người chính>`. Sau khi phân vai, server gửi `PLAYER_STATE <điểm_theo_đơn_vị_0,01> <quyền_bỏ_qua>` và `ROUND_QUESTION` có cùng cấu trúc trường với `QUESTION`. Thời hạn trong `ROUND_QUESTION` tùy theo vai trò. Khi chốt lượt chính thức, server gửi `ROUND_RESULT <đáp_án_đúng> <trạng_thái> <điểm_mới> <điểm_thay_đổi>` trước câu tiếp theo. Trạng thái là `MAIN`, `SKIPPED`, `CORRECT`, `WRONG`, `TIMEOUT` hoặc `SPECTATOR`. Hai trường điểm dùng đơn vị `0,01`. Khi ván kết thúc, server gửi `GAME_WON <tên> <điểm>` nếu có người thắng, hoặc `GAME_NO_WINNER` nếu mọi người bị loại. Nếu chỉ còn một người trong vòng chọn, người đó nhận `GAME_WON`. Sau thông báo kết quả, tất cả người còn kết nối nhận `LOBBY` và trở về phòng chờ. Client nhận các thông báo này ngay cả khi đang chờ nhập.

Server trả một dòng lỗi khi cần, ví dụ `400 BAD_REQUEST`, `401 INVALID_CREDENTIALS` hoặc `409 ALREADY_LOGGED_IN`. Server ghép dữ liệu cho đến hết dòng và xử lý các lệnh theo thứ tự nhận trên từng kết nối. `src/accounts.h` kiểm tra quy tắc, đọc/ghi và xác thực tài khoản.
