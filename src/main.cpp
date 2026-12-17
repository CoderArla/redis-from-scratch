#include <iostream>
#include <cstdlib>
#include <string>
#include <cstring>
#include <unistd.h>
#include <sys/types.h>
#include <thread>
#include <chrono>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include<string>
#include<algorithm>
#include<cctype>
#include <vector>
#include <unordered_map>
#include <utility>
using namespace std;

unordered_map<string, pair<string,chrono::steady_clock::time_point>> kv_store;
unordered_map<string, vector<string>> list_store; // In-memory list store
vector<string>parse_resp_array(const string &resp) {
    vector<string> result;
    size_t pos = 0;
    while (pos < resp.size()) {
        if (resp[pos] == '*') {
            size_t end_pos = resp.find("\r\n", pos);
            if (end_pos == string::npos) break;
            int array_size = stoi(resp.substr(pos + 1, end_pos - pos - 1));
            pos = end_pos + 2;
            for (int i = 0; i < array_size; ++i) {
                if (resp[pos] != '$') break;
                end_pos = resp.find("\r\n", pos);
                if (end_pos == string::npos) break;
                int bulk_size = stoi(resp.substr(pos + 1, end_pos - pos - 1));
                pos = end_pos + 2;
                result.push_back(resp.substr(pos, bulk_size));
                pos += bulk_size + 2; // Skip the bulk data and the trailing \r\n
            }
        } else {
            break;
        }
    }
    return result;
}
string to_upper(string str) {
    transform(str.begin(), str.end(), str.begin(), [](unsigned char c){ return toupper(c); });
    return str;
}
string encode_bulk_string(const string &str) {
    return "$" + to_string(str.size()) + "\r\n" + str + "\r\n";
}
string encode_resp_integer(int value) {
    return ":" + to_string(value) + "\r\n";
}
void handle_client(int client_fd) {
    char buffer[1024];
    while (true) {
        int bytes_received = recv(client_fd, buffer, sizeof(buffer), 0);
        if (bytes_received <= 0) {
            std::cerr << "Client disconnected or error occurred\n";
            break;
        }
        string raw_request(buffer, bytes_received);
        vector<string> parsed_request = parse_resp_array(raw_request);
        if (parsed_request.empty()) {
            std::cerr << "Failed to parse request\n";
            break;
        }
        string command = to_upper(parsed_request[0]);
        string response;
        if (command == "PING") {
            response = "+PONG\r\n";
        } else if (command == "ECHO" && parsed_request.size() > 1) {
              response = encode_bulk_string(parsed_request[1]);
        }
        else if(command=="SET" && parsed_request.size()>=3)
        {
            string key=parsed_request[1];
            string value=parsed_request[2];
            chrono::steady_clock::time_point expiry_time = std::chrono::steady_clock::time_point::max();
            if(parsed_request.size()>=5 && to_upper(parsed_request[3])=="PX")
            {
                int64_t px=stoll(parsed_request[4]);
                expiry_time=chrono::steady_clock::now()+chrono::milliseconds(px);
            }
            kv_store[key]={value,expiry_time};
            response = "+OK\r\n";
        }
        else if(command=="GET" && parsed_request.size()>1)
        {
            auto it = kv_store.find(parsed_request[1]);
            if (it != kv_store.end()) {
                auto [value,expiry_time] = it->second;
                if (chrono::steady_clock::now()>=expiry_time) {
                    kv_store.erase(it);
                    response = "$-1\r\n";
                } else {
                    response = encode_bulk_string(value);
                }
            } else {
                response = "$-1\r\n";
            }
        }
        else if(command=="RPUSH" && parsed_request.size()>2)
        {
            string list_name=parsed_request[1];
            int size=parsed_request.size()-2;
            for(int i=0;i<size;i++)
            {
                list_store[list_name].push_back(parsed_request[i+2]);
            }
            response = encode_resp_integer(list_store[list_name].size());
        }
        else if(command=="LRANGE" && parsed_request.size()>3)
        {
            string list_name=parsed_request[1];
            int start=stoi(parsed_request[2]);
            int stop=stoi(parsed_request[3]);
            int list_size=list_store[list_name].size();
            if(stop<0) stop=list_size+stop;
            if(start<0) start=list_size+start;
            if(start<0) start=0;
            if(stop>=list_size) stop=list_size-1;
            if(start>stop || start>=list_size)
            {
                response="*0\r\n";
            }
            else
            {
                response="*"+to_string(stop-start+1)+"\r\n";
                for(int i=start;i<=stop;i++)
                {
                    response+=encode_bulk_string(list_store[list_name][i]);
                }
            }
        }
        else {
            response = "-ERR unknown command\r\n";
        }
        send(client_fd, response.c_str(), response.size(), 0);
    }
    close(client_fd);
}
int main(int argc, char **argv) {
  // Flush after every std::cout / std::cerr
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  
  int server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) {
   std::cerr << "Failed to create server socket\n";
   return 1;
  }
  
  // Since the tester restarts your program quite often, setting SO_REUSEADDR
  // ensures that we don't run into 'Address already in use' errors
  int reuse = 1;
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
    std::cerr << "setsockopt failed\n";
    return 1;
  }
  
  struct sockaddr_in server_addr;
  server_addr.sin_family = AF_INET;
  server_addr.sin_addr.s_addr = INADDR_ANY;
  server_addr.sin_port = htons(6379);
  
  if (bind(server_fd, (struct sockaddr *) &server_addr, sizeof(server_addr)) != 0) {
    std::cerr << "Failed to bind to port 6379\n";
    return 1;
  }
  
  int connection_backlog = 5;
  if (listen(server_fd, connection_backlog) != 0) {
    std::cerr << "listen failed\n";
    return 1;
  }
  
  struct sockaddr_in client_addr;
  int client_addr_len = sizeof(client_addr);
  std::cout << "Waiting for a client to connect...\n";

  // You can use print statements as follows for debugging, they'll be visible when running tests.
  std::cout << "Logs from your program will appear here!\n";

  // Uncomment the code below to pass the first stage
  // 
  while(true)
  {
    int client_fd=accept(server_fd, (struct sockaddr *) &client_addr, (socklen_t *) &client_addr_len);
    if(client_fd < 0)
    {
      std::cerr << "Failed to accept client connection\n";
      continue;
    }
    std::cout << "Client connected\n";
    std::thread client_thread(handle_client, client_fd);
    client_thread.detach();
  }


  return 0;
}
