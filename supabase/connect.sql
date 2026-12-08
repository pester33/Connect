-- Geometry Dash Connect: phone link through Supabase
-- Run this once in your Supabase project: SQL Editor -> New query -> paste -> Run.
--
-- How it stays safe with only the publishable key:
-- * the table has Row Level Security on and NO policies, so nobody can read or write it directly
-- * apps can only call the functions below, and every function needs the pair code
--   (12+ characters, random), so you only ever see your own commands and answers
-- * old messages are deleted after 5 minutes

create table if not exists public.connect_messages (
  id bigint generated always as identity primary key,
  code text not null,
  payload text not null,
  result text,
  taken boolean not null default false,
  created_at timestamptz not null default now()
);

create index if not exists connect_messages_code_id on public.connect_messages (code, id);

alter table public.connect_messages enable row level security;
revoke all on public.connect_messages from anon, authenticated;

-- AI side: send a command for GD, get its id back
create or replace function public.connect_send(p_code text, p_payload text)
returns bigint
language plpgsql security definer set search_path = public
as $$
declare new_id bigint;
begin
  if p_code is null or length(p_code) < 12 or length(p_code) > 40 then raise exception 'bad pair code'; end if;
  if length(p_payload) > 4000000 then raise exception 'command too big'; end if;
  delete from connect_messages where created_at < now() - interval '5 minutes';
  insert into connect_messages (code, payload) values (upper(p_code), p_payload) returning id into new_id;
  return new_id;
end $$;

-- GD side: take the new commands for this pair code
create or replace function public.connect_poll(p_code text)
returns table (id bigint, payload text)
language plpgsql security definer set search_path = public
as $$
begin
  if p_code is null or length(p_code) < 12 then raise exception 'bad pair code'; end if;
  return query
    update connect_messages m set taken = true
    where m.code = upper(p_code) and not m.taken and m.result is null
    returning m.id, m.payload;
end $$;

-- GD side: answer a command (p_id is numeric so "5" and "5.0" both work)
drop function if exists public.connect_reply(text, numeric, text);
create or replace function public.connect_reply(p_code text, p_id numeric, p_result text)
returns void
language plpgsql security definer set search_path = public
as $$
begin
  if p_code is null or length(p_code) < 12 then raise exception 'bad pair code'; end if;
  if length(p_result) > 8000000 then p_result := '{"ok":false,"error":"Answer too big"}'; end if;
  update connect_messages set result = p_result where code = upper(p_code) and id = p_id::bigint;
end $$;

-- AI side: pick up the answer (removes the message), null while GD hasn't answered
create or replace function public.connect_result(p_code text, p_id bigint)
returns text
language plpgsql security definer set search_path = public
as $$
declare r text;
begin
  if p_code is null or length(p_code) < 12 then raise exception 'bad pair code'; end if;
  delete from connect_messages where code = upper(p_code) and id = p_id and result is not null returning result into r;
  return r;
end $$;

-- AI side: take back a command nobody picked up
create or replace function public.connect_cancel(p_code text, p_id bigint)
returns void
language plpgsql security definer set search_path = public
as $$
begin
  delete from connect_messages where code = upper(p_code) and id = p_id and not taken;
end $$;

revoke execute on function public.connect_send(text, text), public.connect_poll(text),
  public.connect_reply(text, numeric, text), public.connect_result(text, bigint),
  public.connect_cancel(text, bigint) from public;
grant execute on function public.connect_send(text, text), public.connect_poll(text),
  public.connect_reply(text, numeric, text), public.connect_result(text, bigint),
  public.connect_cancel(text, bigint) to anon, authenticated;

notify pgrst, 'reload schema';
