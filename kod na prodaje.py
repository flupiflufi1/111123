from pyrogram import Client
from pyrogram.errors import FloodWait
import time

# Замените эти значения на ваши данные
api_id = '25526155'
api_hash = 'b2d46bff5e259f1f269d2724af19daea'


app = Client("my_account", api_id=api_id, api_hash=api_hash)

def create_channel(channel_name):
    try:
        # Создание канала
        channel = app.create_channel(title=channel_name, description="Description of the channel")

        # Получение приватной ссылки
        invite_link = app.create_chat_invite_link(chat_id=channel.id, member_limit=0, creates_join_request=True)  # Бесконечное количество заявок

        # Запись ссылки в файл
        with open('channels.txt', 'a') as file:
            file.write(f"{channel_name}: {invite_link.invite_link}\n")

        print(f"Channel {channel_name} created with invite link: {invite_link.invite_link}")
    except FloodWait as e:
        print(f"FloodWait: {e.x} seconds")
        time.sleep(e.x)
        create_channel(channel_name)
    except Exception as e:
        print(f"Error creating channel {channel_name}: {e}")

def main():
    with app:
        # Создание нескольких каналов
        channel_names = ["Channel1", "Channel2", "Channel3"]
        for name in channel_names:
            create_channel(name)

if __name__ == "__main__":
    main()